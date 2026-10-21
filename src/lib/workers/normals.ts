// Smooth vertex normals for DSON meshes, shared by the mesh worker (first build) and the page
// (after CPU morphs move vertices). Each render vertex sums the area-weighted normals of its
// triangles in double precision; all its splits (three.js vertices along UV seams) take the result.

/** Writes (x, y, z) at unit length into `out` at vertex `s`; a zero sum stays zero. */
function unit(out: Float32Array, s: number, x: number, y: number, z: number) {
  const l = Math.sqrt(x * x + y * y + z * z) || 1
  out[s * 3] = x / l
  out[s * 3 + 1] = y / l
  out[s * 3 + 2] = z / l
}

function add(sum: Float64Array, v: number, x: number, y: number, z: number) {
  sum[v * 3] += x
  sum[v * 3 + 1] += y
  sum[v * 3 + 2] += z
}

/** Normals welded over render vertices (smooth across UV seams), area-weighted, into `out`. */
export function weldNormals(position: Float32Array, renderIndex: Uint32Array, firstSplit: Int32Array, renderTris: Uint32Array, renderCount: number, out: Float32Array, scratch?: { p: Float32Array; n: Float64Array }) {
  const p = scratch?.p ?? new Float32Array(renderCount * 3)
  const sum = scratch?.n ?? new Float64Array(renderCount * 3)
  // gather current positions per render vertex (all splits share one position)
  for (let d = 0; d < renderCount; d++) {
    const s = firstSplit[d]
    if (s < 0) continue
    p[d * 3] = position[s * 3]
    p[d * 3 + 1] = position[s * 3 + 1]
    p[d * 3 + 2] = position[s * 3 + 2]
  }
  sum.fill(0)
  for (let t = 0; t < renderTris.length; t += 3) {
    const a = renderTris[t] * 3, b = renderTris[t + 1] * 3, c = renderTris[t + 2] * 3
    const e1x = p[b] - p[a], e1y = p[b + 1] - p[a + 1], e1z = p[b + 2] - p[a + 2]
    const e2x = p[c] - p[a], e2y = p[c + 1] - p[a + 1], e2z = p[c + 2] - p[a + 2]
    const nx = e1y * e2z - e1z * e2y, ny = e1z * e2x - e1x * e2z, nz = e1x * e2y - e1y * e2x
    sum[a] += nx
    sum[a + 1] += ny
    sum[a + 2] += nz
    sum[b] += nx
    sum[b + 1] += ny
    sum[b + 2] += nz
    sum[c] += nx
    sum[c + 1] += ny
    sum[c + 2] += nz
  }
  for (let i = 0; i < renderIndex.length; i++) {
    const d = renderIndex[i] * 3
    unit(out, i, sum[d], sum[d + 1], sum[d + 2])
  }
}

/**
 * Keeps a mesh's welded normals up to date as CPU morphs move its vertices: all of them, or only
 * around the vertices that moved, which is what a slider step or a joint corrective needs.
 */
export class NormalWelder {
  private scratch: { p: Float32Array; n: Float64Array } | null = null
  /** Render vertex -> its triangles, built on first partial use. */
  private vertTris: { start: Int32Array; tris: Int32Array } | null = null
  /** Partial updates' working space, made on first use: which vertices and triangles this pass met, and the sums. */
  private work: { vertexPass: Int32Array; triPass: Int32Array; affected: Int32Array; sum: Float64Array } | null = null
  private pass = 0

  constructor(
    private renderIndex: Uint32Array,
    private firstSplit: Int32Array,
    private nextSplit: Int32Array,
    private renderTris: Uint32Array,
    private renderCount: number,
  ) {}

  full(position: Float32Array, out: Float32Array) {
    this.scratch ??= { p: new Float32Array(this.renderCount * 3), n: new Float64Array(this.renderCount * 3) }
    weldNormals(position, this.renderIndex, this.firstSplit, this.renderTris, this.renderCount, out, this.scratch)
  }

  /**
   * Recomputes the normals the moved three.js vertices `moved` affect: every vertex of a triangle
   * that touches one. Returns the range of three.js vertices written, or null when nothing was.
   * Falls back to `full` when most of the mesh moved.
   */
  partial(position: Float32Array, out: Float32Array, moved: ArrayLike<number>): [number, number] | null {
    if (moved.length > this.renderIndex.length / 4) {
      this.full(position, out)
      return [0, this.renderIndex.length - 1]
    }
    const adj = this.adjacency()
    const tris = this.renderTris
    const w = (this.work ??= {
      vertexPass: new Int32Array(this.renderCount),
      triPass: new Int32Array(tris.length / 3),
      affected: new Int32Array(this.renderCount),
      sum: new Float64Array(this.renderCount * 3),
    })
    const { vertexPass, triPass, affected, sum } = w
    const pass = ++this.pass
    // the render vertices that moved, then every vertex sharing a triangle with one
    let count = 0
    for (let i = 0; i < moved.length; i++) {
      const v = this.renderIndex[moved[i]]
      for (let k = adj.start[v]; k < adj.start[v + 1]; k++) {
        const t = adj.tris[k] * 3
        for (let j = 0; j < 3; j++) {
          const u = tris[t + j]
          if (vertexPass[u] !== pass) {
            vertexPass[u] = pass
            affected[count++] = u
            sum[u * 3] = sum[u * 3 + 1] = sum[u * 3 + 2] = 0
          }
        }
      }
    }
    // each triangle around them once: its normal goes to the corners being recomputed
    const at = this.firstSplit
    for (let i = 0; i < count; i++) {
      const u = affected[i]
      for (let k = adj.start[u]; k < adj.start[u + 1]; k++) {
        const ti = adj.tris[k]
        if (triPass[ti] === pass) continue
        triPass[ti] = pass
        const t = ti * 3
        const va = tris[t], vb = tris[t + 1], vc = tris[t + 2]
        const a = at[va] * 3, b = at[vb] * 3, c = at[vc] * 3
        const e1x = position[b] - position[a], e1y = position[b + 1] - position[a + 1], e1z = position[b + 2] - position[a + 2]
        const e2x = position[c] - position[a], e2y = position[c + 1] - position[a + 1], e2z = position[c + 2] - position[a + 2]
        const nx = e1y * e2z - e1z * e2y, ny = e1z * e2x - e1x * e2z, nz = e1x * e2y - e1y * e2x
        if (vertexPass[va] === pass) add(sum, va, nx, ny, nz)
        if (vertexPass[vb] === pass) add(sum, vb, nx, ny, nz)
        if (vertexPass[vc] === pass) add(sum, vc, nx, ny, nz)
      }
    }
    let lo = Infinity, hi = -1
    for (let i = 0; i < count; i++) {
      const u = affected[i]
      const x = sum[u * 3], y = sum[u * 3 + 1], z = sum[u * 3 + 2]
      for (let s = this.firstSplit[u]; s >= 0; s = this.nextSplit[s]) {
        unit(out, s, x, y, z)
        if (s < lo) lo = s
        if (s > hi) hi = s
      }
    }
    return hi < 0 ? null : [lo, hi]
  }

  private adjacency() {
    if (this.vertTris) return this.vertTris
    const n = this.renderCount, tris = this.renderTris
    const start = new Int32Array(n + 1)
    for (let i = 0; i < tris.length; i++) start[tris[i] + 1]++
    for (let v = 0; v < n; v++) start[v + 1] += start[v]
    const fill = start.slice(0, n)
    const list = new Int32Array(tris.length)
    for (let i = 0; i < tris.length; i++) list[fill[tris[i]]++] = (i / 3) | 0
    return (this.vertTris = { start, tris: list })
  }
}
