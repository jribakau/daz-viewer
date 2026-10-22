// A position-based settle for dForce surfaces. One job holds every dynamic mesh and every
// collider: collision layers are sided constraints, not separate solves.
//
// Substeps shrink until the fastest collider vertex moves less than half the gap, and the side a
// vertex is on is taken from where it was, so a limb sweeping through cloth pushes it out the
// side it started on. Pinning does not scale with that count: strength 0 is infinite mass, and a
// partial strength is blended once after the solve.
//
// Because the side is kept, a vertex that starts inside a lower layer (a fitted shape overlapping
// the body) would stay inside; those are moved out along the nearest face before the first step.

export interface SettleMesh {
  /** Morphed cage at the memorized pose, in the space the whole job shares. */
  rest: Float32Array
  /** The same cage skinned at the target pose. */
  posed: Float32Array
  tris: Uint32Array
  /** Polygon boundaries: row i is `polyVerts[polyStart[i] .. polyStart[i+1]]`. */
  polyStart: Int32Array
  polyVerts: Int32Array
  /** 0 collider only, 1 dynamic, 2 add-on (simulated, its faces are not colliders). */
  kind: 0 | 1 | 2
  /** 0 pinned, 1 free. Already Dynamics Strength × influence. */
  strength: Float32Array
  stretch: Float32Array
  shear: Float32Array
  bend: Float32Array
  buckling: Float32Array
  bucklingRatio: Float32Array
  density: Float32Array
  contraction: Float32Array
  damping: Float32Array
  friction: Float32Array
  offset: Float32Array
  layer: Int16Array
  selfCollide: Uint8Array
  /** 0: simulated, but neither pushed by faces nor a face that pushes. */
  collide: Uint8Array
  visible: Uint8Array
  gravity: [number, number, number]
}

/** The figure's layer: below any a surface can set, so cloth always lies outside the body. */
export const BODY_LAYER = -0x8000

export interface SettleOptions {
  /** Air resistance, DAZ's 0.15 when omitted. */
  air?: number
  /** Forces the pose-transition substep count. The motion rule is used when omitted. */
  substeps?: number
  iterations?: number
}

const DT = 1 / 30
const DEPTH = 3
const CAP = 2
const CELL = 2

interface Edge {
  a: number
  b: number
  rest: number
  stiff: number
  kind: 'stretch' | 'shear' | 'bend'
  ratio: number
  buckle: number
}

interface Tri {
  mesh: number
  a: number
  b: number
  c: number
  layer: number
  offset: number
  friction: number
  self: number
}

function dist(p: Float32Array, a: number, b: number): number {
  const dx = p[b * 3] - p[a * 3], dy = p[b * 3 + 1] - p[a * 3 + 1], dz = p[b * 3 + 2] - p[a * 3 + 2]
  return Math.hypot(dx, dy, dz)
}

function compliance(stiffness: number): number {
  const s = Math.min(1, Math.max(stiffness, 0.01))
  return ((1 - s) / s) * 0.02
}

function build(meshes: SettleMesh[]) {
  let nv = 0
  const base: number[] = []
  for (const m of meshes) {
    base.push(nv)
    nv += m.rest.length / 3
  }
  const rest = new Float32Array(nv * 3)
  const posed = new Float32Array(nv * 3)
  const strength = new Float32Array(nv)
  const damping = new Float32Array(nv)
  const density = new Float32Array(nv)
  const friction = new Float32Array(nv)
  const offset = new Float32Array(nv)
  const layer = new Int16Array(nv)
  const visible = new Uint8Array(nv)
  const collides = new Uint8Array(nv)
  const grav = new Float32Array(nv * 3)
  const meshOf = new Int32Array(nv)
  const dynamic = new Uint8Array(nv)
  for (let mi = 0; mi < meshes.length; mi++) {
    const m = meshes[mi]
    const o = base[mi]
    const n = m.rest.length / 3
    rest.set(m.rest, o * 3)
    posed.set(m.posed, o * 3)
    const sim = m.kind !== 0
    for (let v = 0; v < n; v++) {
      const i = o + v
      strength[i] = sim && m.visible[v] ? m.strength[v] : 0
      damping[i] = m.damping[v]
      density[i] = m.density[v] > 1 ? m.density[v] : 180
      friction[i] = m.friction[v]
      offset[i] = m.offset[v] > 0 ? m.offset[v] : 0.05
      layer[i] = m.layer[v]
      visible[i] = m.visible[v]
      collides[i] = m.collide[v]
      dynamic[i] = sim && m.visible[v] ? 1 : 0
      meshOf[i] = mi
      grav[i * 3] = m.gravity[0]
      grav[i * 3 + 1] = m.gravity[1]
      grav[i * 3 + 2] = m.gravity[2]
    }
  }
  const g = (mi: number, v: number) => base[mi] + v
  const edges: Edge[] = []
  const seen = new Map<number, number>()
  const add = (a: number, b: number, stiff: number, kind: Edge['kind'], ratio = 1, buckle = 0) => {
    if (a === b) return
    const lo = Math.min(a, b), hi = Math.max(a, b)
    const key = lo * nv + hi + (kind === 'stretch' ? 0 : kind === 'shear' ? nv * nv : 2 * nv * nv)
    if (seen.has(key)) return
    const span = dist(rest, a, b)
    if (span < 1e-6) return
    const scale = kind === 'stretch' ? (meshes[meshOf[a]].contraction[a - base[meshOf[a]]] + meshes[meshOf[b]].contraction[b - base[meshOf[b]]]) * 0.5 : 1
    seen.set(key, edges.length)
    edges.push({ a, b, rest: span * scale, stiff, kind, ratio, buckle })
  }
  const tris: Tri[] = []
  // opposite vertex of an edge the first time a triangle uses it, for the bend hinge
  const hinge = new Map<number, number>()
  for (let mi = 0; mi < meshes.length; mi++) {
    const m = meshes[mi]
    const n = m.rest.length / 3
    if (m.kind !== 0) {
      for (let p = 0; p < m.polyStart.length - 1; p++) {
        const s = m.polyStart[p], e = m.polyStart[p + 1]
        const cnt = e - s
        if (cnt < 2) continue
        for (let k = 0; k < cnt; k++) {
          const a = g(mi, m.polyVerts[s + k]), b = g(mi, m.polyVerts[s + ((k + 1) % cnt)])
          add(a, b, (m.stretch[m.polyVerts[s + k]] + m.stretch[m.polyVerts[s + ((k + 1) % cnt)]]) * 0.5, 'stretch')
        }
        if (cnt === 4) {
          const v0 = m.polyVerts[s], v1 = m.polyVerts[s + 1], v2 = m.polyVerts[s + 2], v3 = m.polyVerts[s + 3]
          const sh = (m.shear[v0] + m.shear[v1] + m.shear[v2] + m.shear[v3]) * 0.25
          add(g(mi, v0), g(mi, v2), sh, 'shear')
          add(g(mi, v1), g(mi, v3), sh, 'shear')
        }
      }
    }
    if (m.kind === 2) continue
    for (let t = 0; t < m.tris.length; t += 3) {
      const ia = m.tris[t], ib = m.tris[t + 1], ic = m.tris[t + 2]
      if (ia < 0 || ib < 0 || ic < 0 || ia >= n || ib >= n || ic >= n) continue
      const a = g(mi, ia), b = g(mi, ib), c = g(mi, ic)
      const lay = Math.round((m.layer[ia] + m.layer[ib] + m.layer[ic]) / 3)
      const off = (m.offset[ia] + m.offset[ib] + m.offset[ic]) / 3
      const frRaw = (m.friction[ia] + m.friction[ib] + m.friction[ic]) / 3
      const fr = Number.isFinite(frRaw) ? frRaw : 0.4
      const self = m.selfCollide[ia] || m.selfCollide[ib] || m.selfCollide[ic] ? 1 : 0
      const shown = m.visible[ia] || m.visible[ib] || m.visible[ic] || m.kind === 0
      // a vertex on a colliding and a non-colliding surface collides, so the face needs all three
      if (shown && m.collide[ia] && m.collide[ib] && m.collide[ic]) tris.push({ mesh: mi, a, b, c, layer: lay, offset: off > 0 ? off : 0.05, friction: fr, self })
      if (m.kind === 0) continue
      const corners = [a, b, c]
      for (let k = 0; k < 3; k++) {
        const u = corners[k], v = corners[(k + 1) % 3], opp = corners[(k + 2) % 3]
        const lo = Math.min(u, v), hi = Math.max(u, v)
        const key = lo * nv + hi
        const prev = hinge.get(key)
        if (prev === undefined) hinge.set(key, opp)
        else if (prev !== opp) {
          const stiff = (m.bend[ia] + m.bend[ib] + m.bend[ic]) / 3
          const buck = (m.buckling[ia] + m.buckling[ib] + m.buckling[ic]) / 3
          const ratio = (m.bucklingRatio[ia] + m.bucklingRatio[ib] + m.bucklingRatio[ic]) / 3
          add(prev, opp, stiff, 'bend', ratio, buck)
        }
      }
    }
  }
  const inv = new Float32Array(nv)
  for (let i = 0; i < nv; i++) inv[i] = dynamic[i] && strength[i] > 1e-4 ? 180 / density[i] : 0
  return { nv, base, rest, posed, strength, damping, density, friction, offset, layer, collides, grav, meshOf, dynamic, edges, tris, inv }
}

function hashKey(ix: number, iy: number, iz: number): number {
  return (ix * 73856093) ^ (iy * 19349663) ^ (iz * 83492791)
}

function cellOf(p: number): number {
  return Math.floor(p / CELL)
}

/** Spatial hash of the collision faces over their box in both `a` and `b` (the same array for one pose). */
function bucketTris(tris: Tri[], a: Float32Array, b: Float32Array): Map<number, number[]> {
  const buckets = new Map<number, number[]>()
  for (let t = 0; t < tris.length; t++) {
    const tri = tris[t]
    let minx = Infinity, miny = Infinity, minz = Infinity, maxx = -Infinity, maxy = -Infinity, maxz = -Infinity
    for (let k = 0; k < 6; k++) {
      const v = k % 3 === 0 ? tri.a : k % 3 === 1 ? tri.b : tri.c
      const p = k < 3 ? a : b
      minx = Math.min(minx, p[v * 3])
      miny = Math.min(miny, p[v * 3 + 1])
      minz = Math.min(minz, p[v * 3 + 2])
      maxx = Math.max(maxx, p[v * 3])
      maxy = Math.max(maxy, p[v * 3 + 1])
      maxz = Math.max(maxz, p[v * 3 + 2])
    }
    for (let ix = cellOf(minx); ix <= cellOf(maxx); ix++)
      for (let iy = cellOf(miny); iy <= cellOf(maxy); iy++)
        for (let iz = cellOf(minz); iz <= cellOf(maxz); iz++) {
          const k = hashKey(ix, iy, iz)
          const list = buckets.get(k)
          if (list) list.push(t)
          else buckets.set(k, [t])
        }
  }
  return buckets
}

/**
 * Moves free vertices that start inside, or within the gap of, a lower layer out to the gap along
 * the nearest face of that layer. The nearest face decides inside, so a vertex just outside a thin
 * limb is not sent through it by the face on the far side. Only the start moves: rest lengths keep
 * the fitted shape.
 */
function separateStart(x: Float32Array, built: ReturnType<typeof build>) {
  const { tris, dynamic, meshOf, layer, offset, collides, inv, nv } = built
  const buckets = bucketTris(tris, x, x)
  const reach = Math.ceil(DEPTH / CELL)
  const seen = new Uint32Array(tris.length)
  let stamp = 0
  for (let i = 0; i < nv; i++) {
    if (!dynamic[i] || inv[i] <= 0 || !collides[i]) continue
    const qx = x[i * 3], qy = x[i * 3 + 1], qz = x[i * 3 + 2]
    const cx = cellOf(qx), cy = cellOf(qy), cz = cellOf(qz)
    stamp++
    let best = -1, bestDist = DEPTH, bestSigned = 0
    let bestN: [number, number, number] | null = null
    for (let ix = cx - reach; ix <= cx + reach; ix++)
      for (let iy = cy - reach; iy <= cy + reach; iy++)
        for (let iz = cz - reach; iz <= cz + reach; iz++) {
          const list = buckets.get(hashKey(ix, iy, iz))
          if (!list) continue
          for (const t of list) {
            if (seen[t] === stamp) continue
            seen[t] = stamp
            const tri = tris[t]
            if (tri.mesh === meshOf[i] || tri.layer >= layer[i]) continue
            const n = triBasis(x, tri.a, tri.b, tri.c)
            if (!n) continue
            const c = closest(qx, qy, qz, x, tri.a, tri.b, tri.c, n)
            if (c.dist >= bestDist) continue
            best = t
            bestDist = c.dist
            bestSigned = c.signed
            bestN = n
          }
        }
    if (best < 0 || !bestN) continue
    const gap = Math.max(tris[best].offset, offset[i])
    if (bestSigned >= gap) continue
    const push = gap - bestSigned
    x[i * 3] += bestN[0] * push
    x[i * 3 + 1] += bestN[1] * push
    x[i * 3 + 2] += bestN[2] * push
  }
}

/** Pushes dynamic vertices out of faces they were outside of. `prev` is the position at the start of the step. */
function collide(x: Float32Array, prev: Float32Array, built: ReturnType<typeof build>, triPos: Float32Array, triPrev: Float32Array) {
  const { tris, dynamic, meshOf, layer, offset, friction, collides, inv } = built
  const buckets = bucketTris(tris, triPos, triPrev)
  const nv = built.nv
  const seen = new Uint32Array(tris.length)
  let stamp = 1
  for (let i = 0; i < nv; i++) {
    if (!dynamic[i] || inv[i] <= 0 || !collides[i]) continue
    const ix0 = cellOf(Math.min(x[i * 3], prev[i * 3]))
    const ix1 = cellOf(Math.max(x[i * 3], prev[i * 3]))
    const iy0 = cellOf(Math.min(x[i * 3 + 1], prev[i * 3 + 1]))
    const iy1 = cellOf(Math.max(x[i * 3 + 1], prev[i * 3 + 1]))
    const iz0 = cellOf(Math.min(x[i * 3 + 2], prev[i * 3 + 2]))
    const iz1 = cellOf(Math.max(x[i * 3 + 2], prev[i * 3 + 2]))
    stamp++
    if (stamp === 0xffffffff) {
      seen.fill(0)
      stamp = 1
    }
    for (let ix = ix0; ix <= ix1; ix++)
      for (let iy = iy0; iy <= iy1; iy++)
        for (let iz = iz0; iz <= iz1; iz++) {
          const list = buckets.get(hashKey(ix, iy, iz))
          if (!list) continue
          for (const t of list) {
            if (seen[t] === stamp) continue
            seen[t] = stamp
            const tri = tris[t]
            if (tri.a === i || tri.b === i || tri.c === i) continue
            const same = meshOf[i] === tri.mesh
            if (same && !tri.self) continue
            separate(i, tri, x, prev, triPos, triPrev, layer[i], offset[i], friction[i])
          }
        }
  }
}

function triBasis(p: Float32Array, a: number, b: number, c: number): [number, number, number] | null {
  const ax = p[b * 3] - p[a * 3], ay = p[b * 3 + 1] - p[a * 3 + 1], az = p[b * 3 + 2] - p[a * 3 + 2]
  const bx = p[c * 3] - p[a * 3], by = p[c * 3 + 1] - p[a * 3 + 1], bz = p[c * 3 + 2] - p[a * 3 + 2]
  const x = ay * bz - az * by, y = az * bx - ax * bz, z = ax * by - ay * bx
  const len = Math.hypot(x, y, z)
  if (len < 1e-8) return null
  return [x / len, y / len, z / len]
}

/** Closest point of `q` on the triangle in `tri`, and the signed distance along `n`. */
function closest(qx: number, qy: number, qz: number, tri: Float32Array, a: number, b: number, c: number, n: [number, number, number]): { signed: number; dist: number } {
  const abx = tri[b * 3] - tri[a * 3], aby = tri[b * 3 + 1] - tri[a * 3 + 1], abz = tri[b * 3 + 2] - tri[a * 3 + 2]
  const acx = tri[c * 3] - tri[a * 3], acy = tri[c * 3 + 1] - tri[a * 3 + 1], acz = tri[c * 3 + 2] - tri[a * 3 + 2]
  const aqx = qx - tri[a * 3], aqy = qy - tri[a * 3 + 1], aqz = qz - tri[a * 3 + 2]
  const d00 = abx * abx + aby * aby + abz * abz
  const d01 = abx * acx + aby * acy + abz * acz
  const d11 = acx * acx + acy * acy + acz * acz
  const d20 = abx * aqx + aby * aqy + abz * aqz
  const d21 = acx * aqx + acy * aqy + acz * aqz
  const den = d00 * d11 - d01 * d01
  let bv = 0, cv = 0
  if (den > 1e-12) {
    bv = Math.min(1, Math.max(0, (d11 * d20 - d01 * d21) / den))
    cv = Math.min(1, Math.max(0, (d00 * d21 - d01 * d20) / den))
    if (bv + cv > 1) {
      const s = bv + cv
      bv /= s
      cv /= s
    }
  }
  const cx = tri[a * 3] + abx * bv + acx * cv
  const cy = tri[a * 3 + 1] + aby * bv + acy * cv
  const cz = tri[a * 3 + 2] + abz * bv + acz * cv
  const dx = qx - cx, dy = qy - cy, dz = qz - cz
  return { signed: dx * n[0] + dy * n[1] + dz * n[2], dist: Math.hypot(dx, dy, dz) }
}

function separate(i: number, tri: Tri, x: Float32Array, prev: Float32Array, cur: Float32Array, before: Float32Array, particleLayer: number, particleOffset: number, particleFriction: number) {
  const n0 = triBasis(before, tri.a, tri.b, tri.c)
  const n1 = triBasis(cur, tri.a, tri.b, tri.c)
  if (!n0 || !n1) return
  const was = closest(prev[i * 3], prev[i * 3 + 1], prev[i * 3 + 2], before, tri.a, tri.b, tri.c, n0)
  // higher layer hits the outside (positive normal); a lower layer hits the inside; the same layer stays on the side it came from
  let direction: 1 | -1
  if (particleLayer > tri.layer) {
    if (was.signed < -0.05) return
    direction = 1
  } else if (particleLayer < tri.layer) {
    if (was.signed > 0.05) return
    direction = -1
  } else direction = was.signed >= 0 ? 1 : -1
  const now = closest(x[i * 3], x[i * 3 + 1], x[i * 3 + 2], cur, tri.a, tri.b, tri.c, n1)
  const gap = Math.max(tri.offset, particleOffset)
  const target = direction * gap
  if (direction > 0 ? now.signed >= target : now.signed <= target) return
  if (now.dist > DEPTH) return
  // past the edge, not under the face: the closest point is mostly sideways of the vertex
  if (Math.abs(now.signed) < 0.6 * now.dist) return
  const push = Math.min(Math.abs(target - now.signed), CAP)
  const along = Math.sign(target - now.signed)
  x[i * 3] += n1[0] * push * along
  x[i * 3 + 1] += n1[1] * push * along
  x[i * 3 + 2] += n1[2] * push * along
  // friction sheds the part of this step's motion that slid along the face. Velocity is rebuilt
  // from the position afterwards, so the correction has to be on the position.
  const dx = x[i * 3] - prev[i * 3], dy = x[i * 3 + 1] - prev[i * 3 + 1], dz = x[i * 3 + 2] - prev[i * 3 + 2]
  const dn = dx * n1[0] + dy * n1[1] + dz * n1[2]
  const fr = Math.min(0.95, Math.max(0, (tri.friction + particleFriction) * 0.5))
  x[i * 3] -= (dx - n1[0] * dn) * fr
  x[i * 3 + 1] -= (dy - n1[1] * dn) * fr
  x[i * 3 + 2] -= (dz - n1[2] * dn) * fr
}

function solveEdges(x: Float32Array, inv: Float32Array, edges: Edge[], lam: Float64Array) {
  const atScale = 1 / (DT * DT)
  for (let e = 0; e < edges.length; e++) {
    const edge = edges[e]
    const { a, b } = edge
    const wa = inv[a], wb = inv[b]
    const w = wa + wb
    if (w <= 0) continue
    const dx = x[b * 3] - x[a * 3], dy = x[b * 3 + 1] - x[a * 3 + 1], dz = x[b * 3 + 2] - x[a * 3 + 2]
    const len = Math.hypot(dx, dy, dz)
    if (len < 1e-8) continue
    let stiff = edge.stiff
    if (edge.kind === 'bend' && len < edge.rest * edge.ratio) stiff = edge.stiff * edge.buckle
    const C = len - edge.rest
    const nx = dx / len, ny = dy / len, nz = dz / len
    const at = compliance(stiff) * atScale
    const dl = (-C - at * lam[e]) / (w + at)
    lam[e] += dl
    if (wa > 0) {
      x[a * 3] -= nx * wa * dl
      x[a * 3 + 1] -= ny * wa * dl
      x[a * 3 + 2] -= nz * wa * dl
    }
    if (wb > 0) {
      x[b * 3] += nx * wb * dl
      x[b * 3 + 1] += ny * wb * dl
      x[b * 3 + 2] += nz * wb * dl
    }
  }
}

function substepsFor(built: ReturnType<typeof build>, forced: number | undefined): number {
  if (forced && forced > 0) return Math.min(240, Math.floor(forced))
  let maxMove = 0
  let minOffset = Infinity
  const { rest, posed, dynamic, offset, nv } = built
  for (let i = 0; i < nv; i++) {
    if (!dynamic[i]) {
      const dx = posed[i * 3] - rest[i * 3], dy = posed[i * 3 + 1] - rest[i * 3 + 1], dz = posed[i * 3 + 2] - rest[i * 3 + 2]
      const m = Math.hypot(dx, dy, dz)
      if (m > maxMove) maxMove = m
    } else if (offset[i] < minOffset) minOffset = offset[i]
  }
  if (!Number.isFinite(minOffset) || minOffset < 0.05) minOffset = 0.05
  if (maxMove <= 0) return 8
  return Math.min(180, Math.max(8, Math.ceil(maxMove / (0.5 * minOffset))))
}

/** Simulated positions for every mesh, in the same order and space as `rest` / `posed`. */
export function settle(meshes: SettleMesh[], opts: SettleOptions = {}): Float32Array[] {
  const air = opts.air ?? 0.15
  const iterations = opts.iterations ?? 4
  const built = build(meshes)
  const { nv, rest, posed, strength, damping, grav, dynamic, edges, inv } = built
  const x = rest.slice()
  separateStart(x, built)
  const prev = new Float32Array(nv * 3)
  const vel = new Float32Array(nv * 3)
  const triPos = new Float32Array(nv * 3)
  const triPrev = new Float32Array(nv * 3)
  const lam = new Float64Array(edges.length)
  const steps = substepsFor(built, opts.substeps)
  const hold = 16
  const total = steps + hold
  for (let s = 0; s < total; s++) {
    const t0 = Math.min(1, s / steps)
    const t1 = Math.min(1, (s + 1) / steps)
    prev.set(x)
    for (let i = 0; i < nv; i++) {
      const pin = (1 - t1) * rest[i * 3] + t1 * posed[i * 3]
      const pinY = (1 - t1) * rest[i * 3 + 1] + t1 * posed[i * 3 + 1]
      const pinZ = (1 - t1) * rest[i * 3 + 2] + t1 * posed[i * 3 + 2]
      if (!dynamic[i] || inv[i] <= 0) {
        x[i * 3] = pin
        x[i * 3 + 1] = pinY
        x[i * 3 + 2] = pinZ
        vel[i * 3] = vel[i * 3 + 1] = vel[i * 3 + 2] = 0
        continue
      }
      vel[i * 3] += grav[i * 3] * DT
      vel[i * 3 + 1] += grav[i * 3 + 1] * DT
      vel[i * 3 + 2] += grav[i * 3 + 2] * DT
      const dens = Math.max(30, built.density[i])
      const damped = Math.exp(-(damping[i] * 8 + air * (180 / dens)) * DT)
      vel[i * 3] *= damped
      vel[i * 3 + 1] *= damped
      vel[i * 3 + 2] *= damped
      const sp = Math.hypot(vel[i * 3], vel[i * 3 + 1], vel[i * 3 + 2])
      if (sp > 400) {
        const k = 400 / sp
        vel[i * 3] *= k
        vel[i * 3 + 1] *= k
        vel[i * 3 + 2] *= k
      }
      x[i * 3] += vel[i * 3] * DT
      x[i * 3 + 1] += vel[i * 3 + 1] * DT
      x[i * 3 + 2] += vel[i * 3 + 2] * DT
    }
    lam.fill(0)
    for (let it = 0; it < iterations; it++) solveEdges(x, inv, edges, lam)
    for (let i = 0; i < nv; i++) {
      if (dynamic[i]) {
        triPrev[i * 3] = prev[i * 3]
        triPrev[i * 3 + 1] = prev[i * 3 + 1]
        triPrev[i * 3 + 2] = prev[i * 3 + 2]
        triPos[i * 3] = x[i * 3]
        triPos[i * 3 + 1] = x[i * 3 + 1]
        triPos[i * 3 + 2] = x[i * 3 + 2]
      } else {
        triPrev[i * 3] = (1 - t0) * rest[i * 3] + t0 * posed[i * 3]
        triPrev[i * 3 + 1] = (1 - t0) * rest[i * 3 + 1] + t0 * posed[i * 3 + 1]
        triPrev[i * 3 + 2] = (1 - t0) * rest[i * 3 + 2] + t0 * posed[i * 3 + 2]
        triPos[i * 3] = (1 - t1) * rest[i * 3] + t1 * posed[i * 3]
        triPos[i * 3 + 1] = (1 - t1) * rest[i * 3 + 1] + t1 * posed[i * 3 + 1]
        triPos[i * 3 + 2] = (1 - t1) * rest[i * 3 + 2] + t1 * posed[i * 3 + 2]
      }
    }
    // the side test reads the particle from `prev`, which is where it was before this step's integration
    collide(x, prev, built, triPos, triPrev)
    for (let i = 0; i < nv; i++) {
      if (!dynamic[i]) continue
      vel[i * 3] = (x[i * 3] - prev[i * 3]) / DT
      vel[i * 3 + 1] = (x[i * 3 + 1] - prev[i * 3 + 1]) / DT
      vel[i * 3 + 2] = (x[i * 3 + 2] - prev[i * 3 + 2]) / DT
    }
  }
  // a partial strength pulls back toward the skinned pose once, so the step count does not change how pinned it reads
  for (let i = 0; i < nv; i++) {
    if (!dynamic[i]) continue
    const s = strength[i]
    if (s >= 1) continue
    x[i * 3] = posed[i * 3] + (x[i * 3] - posed[i * 3]) * s
    x[i * 3 + 1] = posed[i * 3 + 1] + (x[i * 3 + 1] - posed[i * 3 + 1]) * s
    x[i * 3 + 2] = posed[i * 3 + 2] + (x[i * 3 + 2] - posed[i * 3 + 2]) * s
  }
  return meshes.map((m, mi) => {
    const o = built.base[mi]
    const n = m.rest.length / 3
    return x.slice(o * 3, (o + n) * 3)
  })
}
