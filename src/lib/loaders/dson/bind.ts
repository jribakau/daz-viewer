// Binding a worn item to the figure's body for auto-follow (follow.ts): every item vertex to the
// closest point on the body's unmorphed triangles. Pure arrays in and out, so it runs in the mesh
// worker, which holds both meshes' cages.

export interface SurfaceBinding {
  /** Per follower DSON vertex: three body DSON vertices... */
  verts: Uint32Array
  /** ...and their barycentric weights. */
  weights: Float32Array
  /** Body vertices some binding reads: a morph that moves none of them leaves the item alone. */
  used: Uint8Array
}

/** The body's unmorphed cage: positions (xyz) and triangles. */
export interface BindSurface {
  positions: Float32Array
  tris: Uint32Array
}

/** The item's unmorphed cage positions (xyz). */
export interface BindPoints {
  positions: Float32Array
}

/**
 * Restricts which body triangles an item vertex may bind to. `bodyLimb` is a limb id per body
 * vertex (0 = anywhere). `itemMask` is a bitmask of acceptable limb ids per item vertex (0 = any).
 * A triangle is acceptable when one of its vertices has an allowed limb.
 */
export interface BindFilter {
  bodyLimb: Int16Array
  itemMask: Int32Array
}

/**
 * Binds every vertex of `item` to the closest point on `body`'s triangles, both in their unmorphed
 * shapes. A uniform grid of triangles keeps it to a few hundred milliseconds for a full outfit.
 * `filter`, when set, keeps a shoe vertex off the other foot and off the thigh.
 */
export function bindToSurface(body: BindSurface, item: BindPoints, pairs?: ArrayLike<number>, filter?: BindFilter | null): SurfaceBinding {
  const P = body.positions
  const T = body.tris
  const nt = T.length / 3
  const nvDst = item.positions.length / 3
  const nvSrc = body.positions.length / 3
  const verts = new Uint32Array(nvDst * 3)
  const weights = new Float32Array(nvDst * 3)
  const used = new Uint8Array(nvSrc)

  let minX = Infinity, minY = Infinity, minZ = Infinity
  let maxX = -Infinity, maxY = -Infinity, maxZ = -Infinity
  for (let i = 0; i < T.length; i++) {
    const o = T[i] * 3
    const x = P[o], y = P[o + 1], z = P[o + 2]
    if (x < minX) minX = x
    if (y < minY) minY = y
    if (z < minZ) minZ = z
    if (x > maxX) maxX = x
    if (y > maxY) maxY = y
    if (z > maxZ) maxZ = z
  }
  if (!nt) return { verts, weights, used }

  // about one triangle per cell on average, capped at a few million cells
  const ex = Math.max(maxX - minX, 1e-3), ey = Math.max(maxY - minY, 1e-3), ez = Math.max(maxZ - minZ, 1e-3)
  let cell = Math.cbrt((ex * ey * ez) / nt) * 1.5
  cell = Math.max(cell, Math.cbrt((ex * ey * ez) / 4e6))
  const nx = Math.max(1, Math.ceil(ex / cell)), ny = Math.max(1, Math.ceil(ey / cell)), nz = Math.max(1, Math.ceil(ez / cell))
  const cellOf = (v: number, min: number, n: number) => Math.min(n - 1, Math.max(0, Math.floor((v - min) / cell)))

  // triangles per cell, as compressed rows: count, prefix-sum, fill
  const start = new Uint32Array(nx * ny * nz + 1)
  const range = new Int32Array(nt * 6)
  for (let t = 0; t < nt; t++) {
    const a = T[t * 3] * 3, b = T[t * 3 + 1] * 3, c = T[t * 3 + 2] * 3
    const r = t * 6
    range[r] = cellOf(Math.min(P[a], P[b], P[c]), minX, nx)
    range[r + 1] = cellOf(Math.max(P[a], P[b], P[c]), minX, nx)
    range[r + 2] = cellOf(Math.min(P[a + 1], P[b + 1], P[c + 1]), minY, ny)
    range[r + 3] = cellOf(Math.max(P[a + 1], P[b + 1], P[c + 1]), minY, ny)
    range[r + 4] = cellOf(Math.min(P[a + 2], P[b + 2], P[c + 2]), minZ, nz)
    range[r + 5] = cellOf(Math.max(P[a + 2], P[b + 2], P[c + 2]), minZ, nz)
    for (let k = range[r + 4]; k <= range[r + 5]; k++)
      for (let j = range[r + 2]; j <= range[r + 3]; j++) for (let i = range[r]; i <= range[r + 1]; i++) start[(k * ny + j) * nx + i + 1]++
  }
  for (let i = 1; i < start.length; i++) start[i] += start[i - 1]
  const fill = start.slice(0, -1)
  const tris = new Uint32Array(start[start.length - 1])
  for (let t = 0; t < nt; t++) {
    const r = t * 6
    for (let k = range[r + 4]; k <= range[r + 5]; k++)
      for (let j = range[r + 2]; j <= range[r + 3]; j++) for (let i = range[r]; i <= range[r + 1]; i++) tris[fill[(k * ny + j) * nx + i]++] = t
  }

  const stamp = new Int32Array(nt).fill(-1)
  // Shaved off the cell-wall distance so float error cannot hide a strictly closer triangle on the face.
  const WALL_SLACK = 1e-4
  const D = item.positions
  const maxR = Math.max(nx, ny, nz)
  const triOk = filter ? (t: number, mask: number): boolean => {
    if (!mask) return true
    for (let k = 0; k < 3; k++) {
      const limb = filter.bodyLimb[T[t * 3 + k]] ?? 0
      if (!limb || mask & (1 << limb)) return true
    }
    return false
  } : null
  // closest point on triangle (Ericson, Real-Time Collision Detection 5.1.5), as barycentric u, v, w
  let bu = 0, bv = 0, bw = 0
  const closest = (px: number, py: number, pz: number, a: number, b: number, c: number): number => {
    const ax = P[a], ay = P[a + 1], az = P[a + 2]
    const abx = P[b] - ax, aby = P[b + 1] - ay, abz = P[b + 2] - az
    const acx = P[c] - ax, acy = P[c + 1] - ay, acz = P[c + 2] - az
    const apx = px - ax, apy = py - ay, apz = pz - az
    const d1 = abx * apx + aby * apy + abz * apz
    const d2 = acx * apx + acy * apy + acz * apz
    const bpx = px - P[b], bpy = py - P[b + 1], bpz = pz - P[b + 2]
    const d3 = abx * bpx + aby * bpy + abz * bpz
    const d4 = acx * bpx + acy * bpy + acz * bpz
    const cpx = px - P[c], cpy = py - P[c + 1], cpz = pz - P[c + 2]
    const d5 = abx * cpx + aby * cpy + abz * cpz
    const d6 = acx * cpx + acy * cpy + acz * cpz
    const vc = d1 * d4 - d3 * d2
    const vb = d5 * d2 - d1 * d6
    const va = d3 * d6 - d5 * d4
    // weights of b and c; a gets the rest
    let v: number
    let w: number
    if (d1 <= 0 && d2 <= 0) (v = 0), (w = 0)
    else if (d3 >= 0 && d4 <= d3) (v = 1), (w = 0)
    else if (vc <= 0 && d1 >= 0 && d3 <= 0) (v = d1 / (d1 - d3)), (w = 0)
    else if (d6 >= 0 && d5 <= d6) (v = 0), (w = 1)
    else if (vb <= 0 && d2 >= 0 && d6 <= 0) (v = 0), (w = d2 / (d2 - d6))
    else if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0) (w = (d4 - d3) / (d4 - d3 + (d5 - d6))), (v = 1 - w)
    else {
      const denom = 1 / (va + vb + vc)
      v = vb * denom
      w = vc * denom
    }
    bu = 1 - v - w
    bv = v
    bw = w
    const qx = ax + abx * v + acx * w - px
    const qy = ay + aby * v + acy * w - py
    const qz = az + abz * v + acz * w - pz
    return qx * qx + qy * qy + qz * qz
  }

  for (let v = 0; v < nvDst; v++) {
    const px = D[v * 3], py = D[v * 3 + 1], pz = D[v * 3 + 2]
    const mask = filter ? filter.itemMask[v] : 0
    const ci = cellOf(px, minX, nx), cj = cellOf(py, minY, ny), ck = cellOf(pz, minZ, nz)
    // Clamped in from outside the grid: the cell does not contain the point, so its walls are not a bound.
    const contained = Math.floor((px - minX) / cell) === ci && Math.floor((py - minY) / cell) === cj && Math.floor((pz - minZ) / cell) === ck
    let best = Infinity
    let bestTri = -1
    let wu = 1, wv = 0, ww = 0
    for (let r = 0; r <= maxR; r++) {
      // cells r rings out are at least (r - 1) cells away
      if (bestTri >= 0 && r > 1 && best <= ((r - 1) * cell) ** 2) break
      for (let k = ck - r; k <= ck + r; k++) {
        if (k < 0 || k >= nz) continue
        for (let j = cj - r; j <= cj + r; j++) {
          if (j < 0 || j >= ny) continue
          const shell = Math.abs(k - ck) === r || Math.abs(j - cj) === r
          for (let i = ci - r; i <= ci + r; i += shell ? 1 : Math.max(1, 2 * r)) {
            if (i < 0 || i >= nx) continue
            const c = (k * ny + j) * nx + i
            for (let s = start[c], e = start[c + 1]; s < e; s++) {
              const t = tris[s]
              if (stamp[t] === v) continue
              stamp[t] = v
              if (triOk && !triOk(t, mask)) continue
              const d = closest(px, py, pz, T[t * 3] * 3, T[t * 3 + 1] * 3, T[t * 3 + 2] * 3)
              if (d < best) {
                best = d
                bestTri = t
                wu = bu
                wv = bv
                ww = bw
              }
            }
          }
        }
      }
      // Ring 0 holds every triangle that meets the cell. A point inside that cell, closer to its hit
      // than to the nearest wall, has no strictly closer triangle outside it. Ties (d < best) stay.
      if (r === 0 && contained && bestTri >= 0) {
        const dx = Math.min(px - (minX + ci * cell), minX + (ci + 1) * cell - px)
        const dy = Math.min(py - (minY + cj * cell), minY + (cj + 1) * cell - py)
        const dz = Math.min(pz - (minZ + ck * cell), minZ + (ck + 1) * cell - pz)
        const wall = Math.min(dx, dy, dz) - WALL_SLACK
        if (wall > 0 && best <= wall * wall) break
      }
    }
    if (bestTri < 0) continue
    verts[v * 3] = T[bestTri * 3]
    verts[v * 3 + 1] = T[bestTri * 3 + 1]
    verts[v * 3 + 2] = T[bestTri * 3 + 2]
    weights[v * 3] = wu
    weights[v * 3 + 1] = wv
    weights[v * 3 + 2] = ww
  }
  for (let k = 0; pairs && k + 1 < pairs.length; k += 2) {
    const g = pairs[k], b = pairs[k + 1]
    if (g < 0 || g >= nvDst || b < 0 || b >= nvSrc) continue
    verts[g * 3] = verts[g * 3 + 1] = verts[g * 3 + 2] = b
    weights[g * 3] = 1
    weights[g * 3 + 1] = weights[g * 3 + 2] = 0
  }
  for (let i = 0; i < verts.length; i++) if (weights[i] !== 0) used[verts[i]] = 1
  return { verts, weights, used }
}

