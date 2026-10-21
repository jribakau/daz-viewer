// The mesh worker's jobs, run in-process: buffers for drawing, skin weights and morph targets,
// with and without subdivision.

import { describe, expect, it } from 'vitest'
import * as THREE from 'three/webgpu'
import { meshJobs } from '../../src/lib/workers/meshJobs'
import { refine, refineDense } from '../../src/lib/subdiv/catmark'

// a cube with a UV seam on one edge: corner 1's UV differs in the last face
const positions = Float32Array.from([-1, -1, -1, 1, -1, -1, 1, 1, -1, -1, 1, -1, -1, -1, 1, 1, -1, 1, 1, 1, 1, -1, 1, 1])
const quads = [[0, 3, 2, 1], [4, 5, 6, 7], [0, 1, 5, 4], [1, 2, 6, 5], [2, 3, 7, 6], [3, 0, 4, 7]]
const polyStart = Int32Array.from([0, 4, 8, 12, 16, 20, 24])
const polyVerts = Int32Array.from(quads.flat())
const uvs = new Float32Array(9 * 2).map((_, i) => (i % 7) / 7)
const input = (key: number, level: number) => ({
  key,
  positions: positions.slice(),
  polyStart,
  polyVerts,
  polyMaterial: Int32Array.from([0, 0, 0, 1, 1, 1]),
  materialCount: 2,
  uvs,
  overrides: Int32Array.from([5, 3, 8]),
  level,
  boundary: 'edges' as const,
})

describe('mesh jobs', () => {
  it('splits vertices along the UV seam and keeps material groups', () => {
    const out = meshJobs.build(input(1, 0))
    expect(out.renderVertexCount).toBe(8)
    expect(out.renderIndex.length).toBe(9)
    expect(out.groups.map((g) => [g.materialIndex, g.count])).toEqual([[0, 18], [1, 18]])
    expect(out.refined).toBe(false)
    // every normal is unit length
    for (let i = 0; i < out.normal.length; i += 3) expect(Math.hypot(out.normal[i], out.normal[i + 1], out.normal[i + 2])).toBeCloseTo(1, 5)
  })

  it('subdivides: positions are the refined cage', () => {
    const out = meshJobs.build(input(2, 2))
    const r = refine({ vertexCount: 8, faceStart: polyStart, faceVerts: polyVerts }, 2)
    expect(out.renderVertexCount).toBe(r.vertexCount)
    const fine = refineDense(r, positions, 3)
    for (let i = 0; i < out.renderIndex.length; i++) {
      const v = out.renderIndex[i]
      expect([out.position[i * 3], out.position[i * 3 + 1], out.position[i * 3 + 2]]).toEqual([fine[v * 3], fine[v * 3 + 1], fine[v * 3 + 2]])
    }
    // the triangle -> cage polygon map covers every cage polygon
    expect(new Set(out.triPoly).size).toBe(6)
    // bounds as three computes them
    const g = new THREE.BufferGeometry().setAttribute('position', new THREE.BufferAttribute(out.position, 3))
    g.computeBoundingBox()
    g.computeBoundingSphere()
    expect(out.bounds.min).toEqual(g.boundingBox!.min.toArray())
    expect(out.bounds.max).toEqual(g.boundingBox!.max.toArray())
    expect(out.bounds.radius).toBeCloseTo(g.boundingSphere!.radius, 5)
  })

  it('morph targets on the subdivided mesh equal subdividing the morphed cage', () => {
    meshJobs.build(input(3, 2))
    const [t] = meshJobs.targets({ key: 3, items: [{ verts: Int32Array.from([6]), deltas: Float32Array.from([0, 1, 0]) }] })
    const r = refine({ vertexCount: 8, faceStart: polyStart, faceVerts: polyVerts }, 2)
    const morphed = positions.slice()
    morphed[6 * 3 + 1] += 1
    const a = refineDense(r, positions, 3), b = refineDense(r, morphed, 3)
    const out = meshJobs.build(input(4, 2))
    for (let i = 0; i < t.indices.length; i++) {
      const v = out.renderIndex[t.indices[i]]
      expect(t.deltas[i * 3 + 1]).toBeCloseTo(b[v * 3 + 1] - a[v * 3 + 1], 5)
    }
    expect(Array.from(t.cage.indices)).toEqual([6])
  })

  it('skin weights refine and stay normalised', () => {
    meshJobs.build(input(5, 1))
    // bottom vertices (y = -1) on bone 0, top on bone 1
    const start = Int32Array.from([0, 1, 2, 3, 4, 5, 6, 7, 8])
    const bone = Int32Array.from([0, 0, 1, 1, 0, 0, 1, 1])
    const weight = new Float32Array(8).fill(1)
    const { skinIndex, skinWeight } = meshJobs.skin({ key: 5, start, bone, weight, rootBone: 0 })
    let mixed = 0
    for (let i = 0; i < skinWeight.length; i += 4) {
      expect(skinWeight[i] + skinWeight[i + 1] + skinWeight[i + 2] + skinWeight[i + 3]).toBeCloseTo(1, 5)
      if (skinWeight[i] > 0 && skinWeight[i] < 1) mixed++
    }
    // vertices refined between the bottom and top rings get both bones
    expect(mixed).toBeGreaterThan(0)
    expect(Math.max(...skinIndex)).toBe(1)
  })

  it('keeps the four strongest influences of many, refined or not', () => {
    // every cage vertex on six of twenty bones, all weights different: refined vertices mix up to
    // two dozen, and keep the strongest eight per level, then four
    const bones = 20
    const dense = new Float32Array(8 * bones)
    const start = new Int32Array(9)
    const bone: number[] = []
    const weight: number[] = []
    for (let v = 0; v < 8; v++) {
      for (let j = 0; j < 6; j++) {
        const b = (v * 2 + j * 3) % bones
        const w = 0.05 + ((v * 7 + j * 11) % 23) / 23 + v * 0.001 + j * 0.0001
        bone.push(b)
        weight.push(w)
        dense[v * bones + b] += w
      }
      start[v + 1] = bone.length
    }
    for (const level of [0, 1]) {
      const key = 20 + level
      const out = meshJobs.build(input(key, level))
      const { skinIndex, skinWeight } = meshJobs.skin({ key, start, bone: Int32Array.from(bone), weight: Float32Array.from(weight), rootBone: 0 })
      // the reference: every bone's weight refined on its own, the four largest, renormalised
      const r = level ? refine({ vertexCount: 8, faceStart: polyStart, faceVerts: polyVerts }, level, 'edges') : null
      const all = r ? refineDense(r, dense, bones) : dense
      for (let i = 0; i < out.renderIndex.length; i++) {
        const row = Array.from(all.subarray(out.renderIndex[i] * bones, (out.renderIndex[i] + 1) * bones))
        const top = row.map((w, b) => [b, w]).filter(([, w]) => w > 1e-6).sort((a, b) => b[1] - a[1]).slice(0, 4)
        const sum = top.reduce((a, [, w]) => a + w, 0)
        const got = new Map<number, number>()
        for (let k = 0; k < 4; k++) if (skinWeight[i * 4 + k]) got.set(skinIndex[i * 4 + k], skinWeight[i * 4 + k])
        expect([...got.keys()].sort((a, b) => a - b)).toEqual(top.map(([b]) => b).sort((a, b) => a - b))
        for (const [b, w] of top) expect(got.get(b)).toBeCloseTo(w / sum, 5)
      }
    }
  })

  it('binds a worn item to the closest points of the body', () => {
    meshJobs.build(input(10, 0))
    // the item: a few points just outside the cube's faces, and one welded to corner 6
    const item = Float32Array.from([1.1, 0, 0, 0, -1.2, 0.3, 0.2, 0.1, 1.05, 1, 1, 1])
    meshJobs.build({ ...input(11, 0), positions: item, polyStart: Int32Array.from([0]), polyVerts: new Int32Array(0), polyMaterial: new Int32Array(0) })
    const b = meshJobs.bind({ body: 10, item: 11, pairs: Int32Array.from([3, 6]) })
    for (let v = 0; v < 4; v++) {
      const w = b.weights.subarray(v * 3, v * 3 + 3)
      expect(w[0] + w[1] + w[2]).toBeCloseTo(1, 5)
      // the bound point lies on the cube, under the item point
      const p = [0, 1, 2].map((c) => [0, 1, 2].reduce((sum, k) => sum + positions[b.verts[v * 3 + k] * 3 + c] * w[k], 0))
      const q = item.subarray(v * 3, v * 3 + 3)
      const off = p.map((x, c) => q[c] - x)
      expect(Math.max(...off.map(Math.abs).sort((a, z) => z - a).slice(1))).toBeLessThan(1e-5)
    }
    // the seam pair copies its body vertex outright
    expect([b.verts[9], b.weights[9]]).toEqual([6, 1])
  })
})
