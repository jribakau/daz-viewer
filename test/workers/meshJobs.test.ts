// The mesh worker's jobs, run in-process: buffers for drawing, skin weights and morph targets,
// with and without subdivision.

import { describe, expect, it } from 'vitest'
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
})
