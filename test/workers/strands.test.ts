// Strand hair (DSON polylines, no polygons) drawn as ribbons: two drawn vertices per strand point,
// opened to width on the page, lying flat on the hair's volume.

import { describe, expect, it } from 'vitest'
import * as THREE from 'three/webgpu'
import { meshJobs } from '../../src/lib/workers/meshJobs'
import { weldNormals } from '../../src/lib/workers/normals'
import { ribbonWidths, widenRibbons, type DsonMesh } from '../../src/lib/loaders/dson/geometry'

// two strands hanging straight down from roots 0.6 cm apart, four points each
const strand = (x: number) => [x, 10, 0, x, 8, 0, x, 6, 0, x, 4, 0]
const positions = Float32Array.from([...strand(0.3), ...strand(-0.3)])
const input = (key: number) => ({
  key,
  positions: positions.slice(),
  polyStart: Int32Array.from([0]),
  polyVerts: new Int32Array(),
  polyMaterial: new Int32Array(),
  materialCount: 2,
  uvs: new Float32Array(16).map((_, i) => i / 16),
  overrides: null,
  level: 0,
  boundary: 'edges' as const,
  lines: { start: Int32Array.from([0, 4, 8]), verts: Int32Array.from([0, 1, 2, 3, 4, 5, 6, 7]), material: Int32Array.from([0, 1]) },
})

describe('strand ribbons', () => {
  it('draws each strand as a quad strip in its line material', () => {
    const out = meshJobs.build(input(101))
    expect(out.refined).toBe(true)
    expect(out.renderVertexCount).toBe(16)
    expect(out.renderIndex.length).toBe(16)
    expect(out.dsonTris.length).toBe(0)
    // three quads per strand, two triangles each
    expect(out.groups.map((g) => [g.materialIndex, g.count])).toEqual([[0, 18], [1, 18]])
    expect(out.ribbon?.spacing).toBeCloseTo(0.6, 5)
  })

  it('lies across the strand and the way out from the roots', () => {
    const out = meshJobs.build(input(102))
    const r = out.ribbon!
    for (let i = 0; i < out.renderIndex.length; i++) {
      // the strands hang along -y and sit on ±x of the centre, so the ribbon lies along z
      expect(Math.abs(r.side[i * 3 + 2])).toBeCloseTo(1, 5)
      const point = out.renderIndex[i] >> 1
      expect(r.along[i]).toBeCloseTo((point % 4) / 3, 5)
    }
  })

  it('opens to width and faces outward', () => {
    const out = meshJobs.build(input(103))
    const geometry = new THREE.BufferGeometry()
    geometry.setAttribute('position', new THREE.BufferAttribute(out.position, 3))
    const normal = new THREE.BufferAttribute(out.normal, 3)
    geometry.setAttribute('normal', normal)
    const mesh = {
      geometry,
      ribbon: out.ribbon,
      recomputeNormals: () => {
        weldNormals(out.position, out.renderIndex, out.firstSplit, out.renderTris, out.renderVertexCount, normal.array as Float32Array)
        return null
      },
    } as unknown as DsonMesh
    widenRibbons(mesh, [[0.2, 0.1], [0.2, 0.1]])
    for (let i = 0; i < out.renderIndex.length; i++) {
      const point = out.renderIndex[i] >> 1
      // half the width, tapering from 0.2 at the root to 0.1 at the tip
      expect(Math.abs(out.position[i * 3 + 2])).toBeCloseTo((0.2 + (0.1 - 0.2) * ((point % 4) / 3)) / 2, 5)
      const outward = point < 4 ? 1 : -1
      expect(out.normal[i * 3] * outward).toBeGreaterThan(0.99)
    }
  })

  it('gives both edges of a point its skin weights and morph deltas', () => {
    const out = meshJobs.build(input(104))
    // the root of strand one follows bone 1, everything else bone 0
    const start = Int32Array.from([0, 1, 2, 3, 4, 5, 6, 7, 8])
    const bone = Int32Array.from([1, 0, 0, 0, 0, 0, 0, 0])
    const { skinIndex } = meshJobs.skin({ key: 104, start, bone, weight: new Float32Array(8).fill(1), rootBone: 0 })
    for (let i = 0; i < out.renderIndex.length; i++) expect(skinIndex[i * 4]).toBe(out.renderIndex[i] >> 1 === 0 ? 1 : 0)
    const [t] = meshJobs.targets({ key: 104, items: [{ verts: Int32Array.from([2]), deltas: Float32Array.from([0, 0, 5]) }] })
    expect(t.indices.length).toBe(2)
    for (const s of t.indices) expect(out.renderIndex[s] >> 1).toBe(2)
  })

  it('runs its UVs across and along the strand', () => {
    const out = meshJobs.build(input(105))
    for (let i = 0; i < out.renderIndex.length; i++) {
      const rv = out.renderIndex[i]
      expect(out.uv[i * 2]).toBe(rv & 1)
      expect(out.uv[i * 2 + 1]).toBeCloseTo(((rv >> 1) % 4) / 3, 5)
    }
  })

  it('covers what a round strand of the authored width does, with its taper', () => {
    // 0.05 mm authored: 0.005 cm, π/2 wider as a flat ribbon
    const [root, tip] = ribbonWidths(0.05, 0.025, 0.14)
    expect(root).toBeCloseTo(0.005 * (Math.PI / 2), 6)
    expect(tip).toBeCloseTo(root / 2, 6)
    // without an authored width, the gap between roots
    expect(ribbonWidths(null, null, 0.14)).toEqual([0.14, 0.07])
  })
})
