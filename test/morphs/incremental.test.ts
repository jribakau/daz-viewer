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

// What MorphSet.rebuild writes: base plus each active target, in that order, with normals
// normalized only while some target carries normal deltas.
function rebuilt(
  baseP: Float32Array,
  baseN: Float32Array,
  active: { indices: Uint32Array; deltas: Float32Array; normalDeltas?: Float32Array; w: number }[],
) {
  const pos = new Float32Array(baseP)
  const nrm = new Float32Array(baseN)
  let normalsMoved = false
  for (const t of active) {
    for (let j = 0; j < t.indices.length; j++) {
      const o = t.indices[j] * 3
      const d = j * 3
      pos[o] += t.deltas[d] * t.w
      pos[o + 1] += t.deltas[d + 1] * t.w
      pos[o + 2] += t.deltas[d + 2] * t.w
      if (t.normalDeltas) {
        normalsMoved = true
        nrm[o] += t.normalDeltas[d] * t.w
        nrm[o + 1] += t.normalDeltas[d + 1] * t.w
        nrm[o + 2] += t.normalDeltas[d + 2] * t.w
      }
    }
  }
  if (normalsMoved) {
    for (let i = 0; i < nrm.length; i += 3) {
      const l = Math.hypot(nrm[i], nrm[i + 1], nrm[i + 2]) || 1
      nrm[i] /= l
      nrm[i + 1] /= l
      nrm[i + 2] /= l
    }
  }
  return { pos, nrm }
}

function expectSame(got: ArrayLike<number>, want: ArrayLike<number>) {
  let worst = 0
  for (let i = 0; i < want.length; i++) worst = Math.max(worst, Math.abs(got[i] - want[i]))
  expect(worst).toBe(0)
}

/** A mesh with no normal welder, as a glTF / FBX morph target is applied. Vertex 0's normal is not unit length. */
function plainMesh(count: number) {
  const pos = new Float32Array(count * 3)
  const nrm = new Float32Array(count * 3)
  for (let i = 0; i < count; i++) {
    pos[i * 3] = i * 0.01
    pos[i * 3 + 1] = 1
    pos[i * 3 + 2] = -0.25
    nrm[i * 3 + 1] = 1
  }
  nrm[1] = 2
  const geo = new THREE.BufferGeometry()
  geo.setAttribute('position', new THREE.BufferAttribute(pos, 3))
  geo.setAttribute('normal', new THREE.BufferAttribute(nrm, 3))
  return { mesh: new THREE.Mesh(geo), baseP: Float32Array.from(pos), baseN: Float32Array.from(nrm) }
}

function deltaTarget(verts: number[], seed: number) {
  const deltas = new Float32Array(verts.length * 3)
  const normalDeltas = new Float32Array(verts.length * 3)
  for (let i = 0; i < verts.length; i++) {
    deltas[i * 3] = 0.2 * seed
    deltas[i * 3 + 1] = -0.4
    deltas[i * 3 + 2] = 0.15 * i
    normalDeltas[i * 3] = 0.35
    normalDeltas[i * 3 + 1] = 0.2 * seed
    normalDeltas[i * 3 + 2] = -0.55
  }
  return { indices: Uint32Array.from(verts), deltas, normalDeltas }
}

describe('normal-delta morph flush', () => {
  it('matches one rebuild after many edits, uploading only the moved vertices', () => {
    const { mesh, baseP, baseN } = plainMesh(80)
    const verts = [20, 21, 22, 23]
    const target = deltaTarget(verts, 1)
    const morphs = new MorphSet()
    morphs.addCpuTarget('shape', mesh, target)
    const pos = mesh.geometry.attributes.position as THREE.BufferAttribute
    const nrm = mesh.geometry.attributes.normal as THREE.BufferAttribute
    pos.clearUpdateRanges()
    nrm.clearUpdateRanges()
    // REBUILD_EVERY is 400. A full reset on that tick would mark every vertex.
    const steps = 500
    let w = 0
    for (let step = 0; step < steps; step++) {
      w = step === 250 ? 0 : (step + 1) * 0.001
      morphs.set('shape', w)
    }
    const want = rebuilt(baseP, baseN, [{ ...target, w }])
    expectSame(pos.array as Float32Array, want.pos)
    expectSame(nrm.array as Float32Array, want.nrm)
    expect(pos.updateRanges).toHaveLength(steps)
    for (const r of pos.updateRanges) {
      expect(r.start).toBe(verts[0] * 3)
      expect(r.count).toBe(verts.length * 3)
    }
    morphs.set('shape', 0)
    const cleared = rebuilt(baseP, baseN, [])
    expectSame(pos.array as Float32Array, cleared.pos)
    expectSame(nrm.array as Float32Array, cleared.nrm)
    expect(nrm.array[1]).toBe(2)
    for (const r of pos.updateRanges) {
      expect(r.start).toBe(verts[0] * 3)
      expect(r.count).toBe(verts.length * 3)
    }
  })

  it('matches one rebuild when normal-delta targets overlap', () => {
    const { mesh, baseP, baseN } = plainMesh(48)
    const targets = [deltaTarget([10, 11, 12, 13], 1), deltaTarget([12, 13, 14, 15, 16], 2), { indices: Uint32Array.from([30]), deltas: Float32Array.from([0, 0.5, 0]) }]
    const names = ['a', 'b', 'c']
    const morphs = new MorphSet()
    targets.forEach((t, i) => morphs.addCpuTarget(names[i], mesh, t))
    const pos = mesh.geometry.attributes.position as THREE.BufferAttribute
    pos.clearUpdateRanges()
    const weights = [0, 0, 0]
    const order: number[] = []
    let seed = 11
    const rand = () => ((seed = (seed * 16807) % 2147483647) / 2147483647)
    for (let step = 0; step < 300; step++) {
      const k = step % 3
      const w = rand() < 0.2 ? 0 : rand() * 1.7
      weights[k] = w
      morphs.set(names[k], w)
      const at = order.indexOf(k)
      if (w === 0) {
        if (at >= 0) order.splice(at, 1)
      } else if (at < 0) order.push(k)
    }
    const want = rebuilt(
      baseP,
      baseN,
      order.map((k) => ({ ...targets[k], w: weights[k] })),
    )
    expectSame(pos.array as Float32Array, want.pos)
    expectSame(mesh.geometry.attributes.normal.array as Float32Array, want.nrm)
    const spans = [
      [10 * 3, 4 * 3],
      [12 * 3, 5 * 3],
      [30 * 3, 3],
    ]
    expect(pos.updateRanges.length).toBeGreaterThan(0)
    for (const r of pos.updateRanges) {
      expect(spans.some(([start, count]) => r.start === start && r.count === count)).toBe(true)
    }
  })
})
