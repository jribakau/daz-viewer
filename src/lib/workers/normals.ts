// Smooth vertex normals for DSON meshes, shared by the mesh worker (first build) and the page
// (after CPU morphs move vertices).

/** Normals welded over render vertices (smooth across UV seams), area-weighted, into `out`. */
export function weldNormals(position: Float32Array, renderIndex: Uint32Array, firstSplit: Int32Array, renderTris: Uint32Array, renderCount: number, out: Float32Array, scratch?: { p: Float32Array; n: Float32Array }) {
  const p = scratch?.p ?? new Float32Array(renderCount * 3)
  const welded = scratch?.n ?? new Float32Array(renderCount * 3)
  // gather current positions per render vertex (all splits share one position)
  for (let d = 0; d < renderCount; d++) {
    const s = firstSplit[d]
    if (s < 0) continue
    p[d * 3] = position[s * 3]
    p[d * 3 + 1] = position[s * 3 + 1]
    p[d * 3 + 2] = position[s * 3 + 2]
  }
  welded.fill(0)
  for (let t = 0; t < renderTris.length; t += 3) {
    const a = renderTris[t] * 3, b = renderTris[t + 1] * 3, c = renderTris[t + 2] * 3
    const e1x = p[b] - p[a], e1y = p[b + 1] - p[a + 1], e1z = p[b + 2] - p[a + 2]
    const e2x = p[c] - p[a], e2y = p[c + 1] - p[a + 1], e2z = p[c + 2] - p[a + 2]
    const nx = e1y * e2z - e1z * e2y, ny = e1z * e2x - e1x * e2z, nz = e1x * e2y - e1y * e2x
    welded[a] += nx
    welded[a + 1] += ny
    welded[a + 2] += nz
    welded[b] += nx
    welded[b + 1] += ny
    welded[b + 2] += nz
    welded[c] += nx
    welded[c + 1] += ny
    welded[c + 2] += nz
  }
  for (let i = 0; i < renderIndex.length; i++) {
    const d = renderIndex[i] * 3
    const l = Math.hypot(welded[d], welded[d + 1], welded[d + 2]) || 1
    out[i * 3] = welded[d] / l
    out[i * 3 + 1] = welded[d + 1] / l
    out[i * 3 + 2] = welded[d + 2] / l
  }
}
