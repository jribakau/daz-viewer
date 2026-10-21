// Our Catmull-Clark against OpenSubdiv's: the same refined vertices in the same order, the same
// quads and the same UVs. reference.json comes from OpenSubdiv itself (make-reference.ts).

import { describe, expect, it } from 'vitest'
import { refine, refineDense, refineSparse, type CageMesh } from '../../src/lib/subdiv/catmark'
import { MESHES, type TestMesh } from './meshes'
import reference from './reference.json'

type Ref = { positions: number[]; faces: number[][]; uvs: number[][] }

function cageOf(m: TestMesh): CageMesh {
  const faceStart = new Int32Array(m.faces.length + 1)
  m.faces.forEach((f, i) => (faceStart[i + 1] = faceStart[i] + f.v.length))
  return {
    vertexCount: m.positions.length,
    faceStart,
    faceVerts: Int32Array.from(m.faces.flatMap((f) => f.v)),
    faceValues: Int32Array.from(m.faces.flatMap((f) => f.uv)),
    values: Float32Array.from(m.uvs.flat()),
  }
}

const close = (a: ArrayLike<number>, b: ArrayLike<number>, tol = 1e-5) => {
  expect(a.length).toBe(b.length)
  let worst = 0
  for (let i = 0; i < a.length; i++) worst = Math.max(worst, Math.abs(a[i] - b[i]))
  expect(worst).toBeLessThan(tol)
}

describe('Catmull-Clark matches OpenSubdiv', () => {
  for (const m of MESHES) {
    const ref = (reference as Record<string, Ref>)[m.name]
    it(m.name, () => {
      const r = refine(cageOf(m), m.level, m.boundary)
      // topology, in OpenSubdiv's vertex order
      expect(r.vertexCount).toBe(ref.positions.length / 3)
      expect(Array.from(r.quads)).toEqual(ref.faces.flat())
      // positions
      close(refineDense(r, Float32Array.from(m.positions.flat()), 3), ref.positions)
      // UVs per quad corner
      const uv: number[] = []
      for (const v of r.quadValues) uv.push(r.values[2 * v], r.values[2 * v + 1])
      close(uv, ref.uvs.flat())
    })
  }
})

describe('refinement helpers', () => {
  const m = MESHES.find((x) => x.name === 'tube with a pole')!
  const r = refine(cageOf(m), 2, 'edges')
  it('sparse refinement equals dense refinement of the same deltas', () => {
    const n = m.positions.length
    const idx = [1, 4, 7]
    const deltas = Float32Array.from([0.1, 0.2, 0.3, -0.5, 0, 0.25, 1, 1, 1])
    const dense = new Float32Array(n * 3)
    idx.forEach((v, i) => dense.set(deltas.subarray(i * 3, i * 3 + 3), v * 3))
    const full = refineDense(r, dense, 3)
    const sparse = refineSparse(r, idx, deltas, 3)
    const back = new Float32Array(full.length)
    sparse.indices.forEach((v, i) => back.set(sparse.data.subarray(i * 3, i * 3 + 3), v * 3))
    close(back, full, 1e-6)
    // and it only lists vertices the deltas reach
    expect(sparse.indices.length).toBeLessThan(r.vertexCount)
  })
  it('every quad knows its cage face', () => {
    expect(r.quadParent.length).toBe(r.quads.length / 4)
    expect(Math.max(...r.quadParent)).toBe(m.faces.length - 1)
  })
})
