// Welded normals: partial updates around moved vertices agree with welding the whole mesh, every
// split of a seam vertex gets one normal, and degenerate triangles give no NaN.

import { describe, expect, it } from 'vitest'
import { meshJobs } from '../../src/lib/workers/meshJobs'
import { NormalWelder, weldNormals } from '../../src/lib/workers/normals'

/** A bumpy n x n grid with a UV seam down one column, subdivided once: irregular enough to matter. */
function mesh() {
  const n = 12
  const nv = (n + 1) * (n + 1)
  const positions = new Float32Array(nv * 3)
  for (let j = 0; j <= n; j++) for (let i = 0; i <= n; i++) positions.set([i * 1.1, Math.sin(i * 0.7) * Math.cos(j * 0.5), j * 0.9 + i * 0.05], (j * (n + 1) + i) * 3)
  const polyStart = [0], polyVerts: number[] = []
  for (let j = 0; j < n; j++)
    for (let i = 0; i < n; i++) {
      const q = [j * (n + 1) + i, j * (n + 1) + i + 1, (j + 1) * (n + 1) + i + 1, (j + 1) * (n + 1) + i]
      if ((i + j) % 5 === 0) {
        polyVerts.push(q[0], q[1], q[2])
        polyStart.push(polyVerts.length)
        polyVerts.push(q[0], q[2], q[3])
      } else polyVerts.push(...q)
      polyStart.push(polyVerts.length)
    }
  const uvs: number[] = []
  for (let v = 0; v < nv; v++) uvs.push((v % (n + 1)) / n, Math.floor(v / (n + 1)) / n)
  // the polygons right of column 6 give their left corners UVs of their own
  const overrides: number[] = []
  for (let p = 0; p + 1 < polyStart.length; p++)
    for (let k = polyStart[p]; k < polyStart[p + 1]; k++)
      if (polyVerts[k] % (n + 1) === 6 && polyVerts[polyStart[p]] % (n + 1) >= 6) {
        overrides.push(p, polyVerts[k], uvs.length / 2)
        uvs.push(0.5, 0.5)
      }
  const np = polyStart.length - 1
  return meshJobs.build({ key: 900, positions, polyStart: Int32Array.from(polyStart), polyVerts: Int32Array.from(polyVerts), polyMaterial: new Int32Array(np), materialCount: 1, uvs: Float32Array.from(uvs), overrides: Int32Array.from(overrides), level: 1, boundary: 'edges' })
}

describe('welded normals', () => {
  it('partial updates agree with a full weld, step after step', () => {
    const m = mesh()
    const count = m.renderIndex.length
    const welder = new NormalWelder(m.renderIndex, m.firstSplit, m.nextSplit, m.renderTris, m.renderVertexCount)
    const pos = m.position.slice()
    const out = new Float32Array(count * 3)
    welder.full(pos, out)
    let seed = 3
    const rnd = () => ((seed = (seed * 16807) % 2147483647) / 2147483647)
    for (let step = 0; step < 40; step++) {
      // move a few render vertices (every split of each, as a morph does)
      const moved: number[] = []
      for (let k = 0; k < 6; k++) {
        const d = Math.floor(rnd() * m.renderVertexCount)
        const dy = rnd() - 0.5
        for (let s = m.firstSplit[d]; s >= 0; s = m.nextSplit[s]) {
          pos[s * 3 + 1] += dy
          moved.push(s)
        }
      }
      const range = welder.partial(pos, out, moved)
      expect(range).not.toBeNull()
      const ref = new Float32Array(count * 3)
      weldNormals(pos, m.renderIndex, m.firstSplit, m.renderTris, m.renderVertexCount, ref)
      let worst = 0
      for (let i = 0; i < ref.length; i++) worst = Math.max(worst, Math.abs(ref[i] - out[i]))
      expect(worst).toBeLessThan(1e-6)
    }
    // splits of one render vertex share its normal
    let seams = 0
    for (let d = 0; d < m.renderVertexCount; d++) {
      const first = m.firstSplit[d]
      for (let s = m.nextSplit[first]; s >= 0; s = m.nextSplit[s]) {
        seams++
        for (let c = 0; c < 3; c++) expect(out[s * 3 + c]).toBe(out[first * 3 + c])
      }
    }
    expect(seams).toBeGreaterThan(0)
  })

  it('gives a zero normal, not NaN, where every triangle is degenerate', () => {
    // two triangles, one of them collapsed onto a line; vertex 3 is only in the collapsed one
    const position = Float32Array.from([0, 0, 0, 1, 0, 0, 0, 1, 0, 2, 0, 0])
    const renderIndex = Uint32Array.from([0, 1, 2, 3])
    const firstSplit = Int32Array.from([0, 1, 2, 3])
    const nextSplit = Int32Array.from([-1, -1, -1, -1])
    const tris = Uint32Array.from([0, 1, 2, 0, 1, 3])
    const out = new Float32Array(12)
    weldNormals(position, renderIndex, firstSplit, tris, 4, out)
    expect(Array.from(out.subarray(9, 12))).toEqual([0, 0, 0])
    expect(Array.from(out.subarray(0, 3))).toEqual([0, 0, 1])
    // a partial update around vertex 3 rewrites the vertices of its triangle, the same way
    const partial = out.slice().fill(NaN, 0, 3).fill(NaN, 9, 12)
    new NormalWelder(renderIndex, firstSplit, nextSplit, tris, 4).partial(position, partial, [3])
    expect(Array.from(partial)).toEqual(Array.from(out))
  })
})
