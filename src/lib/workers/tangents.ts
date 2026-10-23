// Per-vertex tangents for the path tracer's normal maps, as three's BufferGeometry.computeTangents
// makes them (Lengyel's method: UV gradients summed over each vertex's triangles, then made
// perpendicular to its normal, with the handedness in w). The tracer calls that method on any
// geometry without tangents, on the page's thread, at about a microsecond per vertex; this does
// the same arithmetic on typed arrays so the BVH workers can do it instead (bvhJobs.ts).

/**
 * Tangents (xyzw per vertex) for the triangles `index` lists, over `groups` when there are any,
 * as three would compute them. Vertices no triangle uses get zeros, which the tracer reads as "no
 * tangent" and draws without the normal map, as it does for three's.
 */
export function computeTangents(
  position: Float32Array,
  normal: Float32Array,
  uv: Float32Array,
  index: ArrayLike<number> | null,
  groups: readonly { start: number; count: number }[],
): Float32Array {
  const count = position.length / 3
  const vertex = index ? (j: number) => index[j] : (j: number) => j
  const ranges = groups.length ? groups : [{ start: 0, count: index ? index.length : count }]
  // both gradients in one array, (sx, sy, sz, tx, ty, tz) per vertex: a corner updates them together
  const acc = new Float64Array(count * 6)
  const seen = new Uint8Array(count)
  const add = (v: number, sx: number, sy: number, sz: number, tx: number, ty: number, tz: number) => {
    const o = v * 6
    acc[o] += sx
    acc[o + 1] += sy
    acc[o + 2] += sz
    acc[o + 3] += tx
    acc[o + 4] += ty
    acc[o + 5] += tz
  }
  for (const g of ranges) {
    for (let j = g.start, end = g.start + g.count; j < end; j += 3) {
      const a = vertex(j), b = vertex(j + 1), c = vertex(j + 2)
      // every listed corner, degenerate UV included: it still gets a basis below
      seen[a] = 1
      seen[b] = 1
      seen[c] = 1
      const ax = position[a * 3], ay = position[a * 3 + 1], az = position[a * 3 + 2]
      const bx = position[b * 3] - ax, by = position[b * 3 + 1] - ay, bz = position[b * 3 + 2] - az
      const cx = position[c * 3] - ax, cy = position[c * 3 + 1] - ay, cz = position[c * 3 + 2] - az
      const su = uv[a * 2], sv = uv[a * 2 + 1]
      const bu = uv[b * 2] - su, bv = uv[b * 2 + 1] - sv
      const cu = uv[c * 2] - su, cv = uv[c * 2 + 1] - sv
      const r = 1.0 / (bu * cv - cu * bv)
      // degenerate UV triangles (coincident or colinear corners) add nothing
      if (!isFinite(r)) continue
      const sx = (bx * cv + cx * -bv) * r, sy = (by * cv + cy * -bv) * r, sz = (bz * cv + cz * -bv) * r
      const tx = (cx * bu + bx * -cu) * r, ty = (cy * bu + by * -cu) * r, tz = (cz * bu + bz * -cu) * r
      add(a, sx, sy, sz, tx, ty, tz)
      add(b, sx, sy, sz, tx, ty, tz)
      add(c, sx, sy, sz, tx, ty, tz)
    }
  }
  const out = new Float32Array(count * 4)
  for (let v = 0; v < count; v++) {
    if (!seen[v]) continue
    const nx = normal[v * 3], ny = normal[v * 3 + 1], nz = normal[v * 3 + 2]
    const o = v * 6
    const tx = acc[o], ty = acc[o + 1], tz = acc[o + 2]
    // Gram-Schmidt: the summed gradient made perpendicular to the normal
    const d = nx * tx + ny * ty + nz * tz
    let ox = tx - nx * d, oy = ty - ny * d, oz = tz - nz * d
    // as three's normalize() does it: times the reciprocal
    const inv = 1 / (Math.sqrt(ox * ox + oy * oy + oz * oz) || 1)
    ox *= inv
    oy *= inv
    oz *= inv
    // handedness: whether normal x tangent runs with the summed v gradient
    const test = (ny * tz - nz * ty) * acc[o + 3] + (nz * tx - nx * tz) * acc[o + 4] + (nx * ty - ny * tx) * acc[o + 5]
    out[v * 4] = ox
    out[v * 4 + 1] = oy
    out[v * 4 + 2] = oz
    out[v * 4 + 3] = test < 0 ? -1 : 1
  }
  return out
}
