// Rest-pose placement of a garment made for one figure onto another, in two steps.
//
// Bones: each source bone gets a transform onto the bone that leads it. Its centre moves to the
// target joint, and it turns and stretches so the line to the next joint down the limb (thigh to
// knee, foot to the ball) matches the target's. Genesis 8 stands with its feet 40 cm apart and Genesis 9 with
// them 22 cm apart, so the shin leans differently: a translation alone leaves a shoe tilted off
// the foot.
//
// Shape: the source base mesh goes through the same transforms, and each garment vertex near the
// skin moves by how far the target body lies from that transferred base (a G8 bust onto a flatter
// G9 chest). The move is a translation, smoothed over the garment, so neighbouring vertices
// cannot tear apart.

import { bindToSurface, type BindFilter, type BindSurface, type SurfaceBinding } from '../../loaders/dson/bind'
import { matchBone, parseBone } from './bones'

export interface SkinInfluences {
  start: ArrayLike<number>
  bone: ArrayLike<number>
  weight: ArrayLike<number>
}

export interface SkelBone {
  name: string
  parent: string | null
  /** Rest joint centre (cm), as authored in the bone's file. */
  center: [number, number, number]
}

/** p' = R (p − from) + to, with R row-major: a rotation, stretched along the bone. */
export interface Rigid {
  r: Float64Array
  from: [number, number, number]
  to: [number, number, number]
}

/** The joint down the limb that sets a bone's direction, by slot, nearest first. */
const NEXT: Record<string, string[]> = {
  thigh: ['shin'],
  shin: ['foot'],
  foot: ['toes'],
  collar: ['upperarm'],
  upperarm: ['forearm'],
  forearm: ['hand'],
  hand: ['mid1', 'midmc'],
  spine1: ['spine2', 'spine3'],
  spine2: ['spine3'],
  spine3: ['spine4', 'neck1'],
  spine4: ['neck1'],
  neck1: ['neck2', 'head'],
  neck2: ['head'],
}

type V3 = [number, number, number]

const sub = (a: V3, b: V3): V3 => [a[0] - b[0], a[1] - b[1], a[2] - b[2]]
const cross = (a: V3, b: V3): V3 => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
const unit = (a: V3): V3 => {
  const l = Math.hypot(a[0], a[1], a[2])
  return l < 1e-9 ? [0, 0, 0] : [a[0] / l, a[1] / l, a[2] / l]
}

/** Orthonormal frame with z along `dir`, rolled so x is perpendicular to `ref`. Columns x, y, z. */
function frame(dir: V3, ref: V3): [V3, V3, V3] | null {
  const z = unit(dir)
  const x = unit(cross(ref, z))
  if (!x[0] && !x[1] && !x[2]) return null
  return [x, cross(z, x), z]
}

/** Frame `a` onto frame `b`, stretched by `stretch` along the bone (z): B·diag(1, 1, s)·Aᵀ, row-major. */
function between(a: [V3, V3, V3], b: [V3, V3, V3], stretch = 1): Float64Array {
  const r = new Float64Array(9)
  for (let i = 0; i < 3; i++)
    for (let j = 0; j < 3; j++) r[i * 3 + j] = b[0][i] * a[0][j] + b[1][i] * a[1][j] + stretch * b[2][i] * a[2][j]
  return r
}

/** Limb length ratios outside this are a wrong match, not a longer leg. */
const STRETCH: [number, number] = [0.8, 1.25]

const IDENTITY = Float64Array.from([1, 0, 0, 0, 1, 0, 0, 0, 1])

export function findSlot(bones: readonly SkelBone[], side: string, slot: string): SkelBone | undefined {
  let twist: SkelBone | undefined
  for (const b of bones) {
    const p = parseBone(b.name)
    if (p.side !== side || p.slot !== slot) continue
    if (!p.twist) return b
    twist ??= b
  }
  return twist
}

/**
 * A transform for every source bone. A bone whose leader is the same as its parent's
 * (a twist, or a metatarsal on a figure without one) moves with that parent. A bone with no
 * leader moves with its nearest led ancestor, and stays put when it has none.
 */
export function rigidPlan(source: readonly SkelBone[], target: readonly SkelBone[]): Map<string, Rigid> {
  const targetNames = target.map((b) => b.name)
  const targetBy = new Map(target.map((b) => [b.name, b]))
  const sourceBy = new Map(source.map((b) => [b.name, b]))
  const out = new Map<string, Rigid>()
  const leaderOf = new Map<string, string | undefined>()
  const lead = (name: string) => {
    if (!leaderOf.has(name)) leaderOf.set(name, matchBone(name, targetNames))
    return leaderOf.get(name)
  }
  const still: Rigid = { r: IDENTITY, from: [0, 0, 0], to: [0, 0, 0] }

  const visit = (b: SkelBone, depth = 0): Rigid => {
    const done = out.get(b.name)
    if (done) return done
    const parent = b.parent ? sourceBy.get(b.parent) : undefined
    const up = parent && depth < 256 ? visit(parent, depth + 1) : still
    const leader = lead(b.name)
    let ancestorLeader: string | undefined
    for (let p = parent, guard = 0; p && guard < 256; p = p.parent ? sourceBy.get(p.parent) : undefined, guard++) {
      ancestorLeader = lead(p.name)
      if (ancestorLeader) break
    }
    const t = leader ? targetBy.get(leader) : undefined
    if (!t || leader === ancestorLeader) {
      out.set(b.name, up)
      return up
    }
    let r = up.r
    const parsed = parseBone(b.name)
    for (const slot of NEXT[parsed.slot] ?? []) {
      const sc = findSlot(source, parsed.side, slot)
      const tc = findSlot(target, parseBone(t.name).side, slot)
      if (!sc || !tc) continue
      const ds = sub(sc.center, b.center)
      const dt = sub(tc.center, t.center)
      // the reference is picked once, from the source, so both frames roll the same way
      const vertical = Math.abs(unit(ds)[1]) > 0.7
      const ref: V3 = vertical ? [0, 0, 1] : [0, 1, 0]
      const fs = frame(ds, ref)
      const ft = frame(dt, ref)
      const ratio = Math.hypot(...dt) / Math.max(Math.hypot(...ds), 1e-6)
      if (fs && ft) r = between(fs, ft, Math.min(STRETCH[1], Math.max(STRETCH[0], ratio)))
      break
    }
    const rigid: Rigid = { r, from: [...b.center], to: [...t.center] }
    out.set(b.name, rigid)
    return rigid
  }
  for (const b of source) visit(b)
  return out
}

/** Linear blend of the bones' rigid transforms, by skin weight. Unweighted vertices stay. */
export function rigidPositions(positions: Float32Array, skin: SkinInfluences, bones: readonly (Rigid | undefined)[]): Float32Array {
  const n = positions.length / 3
  const out = new Float32Array(positions.length)
  for (let v = 0; v < n; v++) {
    const px = positions[v * 3], py = positions[v * 3 + 1], pz = positions[v * 3 + 2]
    let x = 0, y = 0, z = 0, wsum = 0
    for (let i = skin.start[v]; i < skin.start[v + 1]; i++) {
      const w = skin.weight[i]
      const g = bones[skin.bone[i]]
      if (w <= 0 || !g) continue
      const dx = px - g.from[0], dy = py - g.from[1], dz = pz - g.from[2]
      const r = g.r
      x += w * (r[0] * dx + r[1] * dy + r[2] * dz + g.to[0])
      y += w * (r[3] * dx + r[4] * dy + r[5] * dz + g.to[1])
      z += w * (r[6] * dx + r[7] * dy + r[8] * dz + g.to[2])
      wsum += w
    }
    if (wsum <= 0) {
      out[v * 3] = px
      out[v * 3 + 1] = py
      out[v * 3 + 2] = pz
    } else {
      out[v * 3] = x / wsum
      out[v * 3 + 1] = y / wsum
      out[v * 3 + 2] = z / wsum
    }
  }
  return out
}

/** Vertex `v`'s bound point on `surface` (or any per-vertex vec3 field), or null when unbound. */
function boundPoint(surface: Float32Array, binding: SurfaceBinding, v: number): V3 | null {
  const k = v * 3
  const wa = binding.weights[k], wb = binding.weights[k + 1], wc = binding.weights[k + 2]
  if (wa + wb + wc <= 0) return null
  const a = binding.verts[k] * 3, b = binding.verts[k + 1] * 3, c = binding.verts[k + 2] * 3
  return [
    surface[a] * wa + surface[b] * wb + surface[c] * wc,
    surface[a + 1] * wa + surface[b + 1] * wb + surface[c + 1] * wc,
    surface[a + 2] * wa + surface[b + 2] * wb + surface[c + 2] * wc,
  ]
}

export interface ShapeOptions {
  /** Garment vertices this close to the transferred base (cm) take the whole correction. */
  near: number
  /** ...and none past this distance. */
  far: number
  /** No vertex moves farther than this (cm). */
  cap: number
  /** Laplacian passes over the garment's cage. */
  smooth: number
}

export const SHAPE_DEFAULTS: ShapeOptions = { near: 1.5, far: 5, cap: 6, smooth: 8 }

/**
 * How far each garment vertex moves so its distance from the body is the distance it had from
 * the source base. `base` is the source base already through the bone transfer; `target` is the
 * body it now dresses. `correspond` gives each base vertex its target point when the two share
 * a topology; otherwise the nearest target point stands in (`baseFilter` keeps a leg on its leg).
 * `baseToTarget` is that nearest-point binding when the caller already has it for this figure pair.
 */
export function shapeCorrection(
  item: Float32Array,
  itemTris: ArrayLike<number>,
  base: BindSurface,
  target: BindSurface,
  opts: {
    sameTopology: boolean
    baseFilter?: BindFilter | null
    itemFilter?: BindFilter | null
    shape?: ShapeOptions
    /** Ignored when the bases share a topology and a vertex count. */
    baseToTarget?: SurfaceBinding
  },
): Float32Array {
  const o = opts.shape ?? SHAPE_DEFAULTS
  const nb = base.positions.length / 3
  // the target point of every base vertex, as a displacement
  const baseDelta = new Float32Array(nb * 3)
  if (opts.sameTopology && target.positions.length === base.positions.length) {
    for (let i = 0; i < baseDelta.length; i++) baseDelta[i] = target.positions[i] - base.positions[i]
  } else {
    const toTarget = opts.baseToTarget ?? bindToSurface(target, { positions: base.positions }, undefined, opts.baseFilter)
    for (let v = 0; v < nb; v++) {
      const p = boundPoint(target.positions, toTarget, v)
      if (!p) continue
      baseDelta[v * 3] = p[0] - base.positions[v * 3]
      baseDelta[v * 3 + 1] = p[1] - base.positions[v * 3 + 1]
      baseDelta[v * 3 + 2] = p[2] - base.positions[v * 3 + 2]
    }
  }

  const n = item.length / 3
  const delta = new Float32Array(item.length)
  const onBase = bindToSurface(base, { positions: item }, undefined, opts.itemFilter)
  for (let v = 0; v < n; v++) {
    const k = v * 3
    const s = boundPoint(base.positions, onBase, v)
    if (!s) continue
    const dist = Math.hypot(item[k] - s[0], item[k + 1] - s[1], item[k + 2] - s[2])
    const w = dist <= o.near ? 1 : dist >= o.far ? 0 : (o.far - dist) / (o.far - o.near)
    if (w <= 0) continue
    const d = boundPoint(baseDelta, onBase, v)!
    delta[k] = d[0] * w
    delta[k + 1] = d[1] * w
    delta[k + 2] = d[2] * w
  }
  const smoothed = laplacian(delta, itemTris, n, o.smooth)
  const out = new Float32Array(item.length)
  for (let v = 0; v < n; v++) {
    const k = v * 3
    let dx = smoothed[k], dy = smoothed[k + 1], dz = smoothed[k + 2]
    const len = Math.hypot(dx, dy, dz)
    if (len > o.cap) {
      const f = o.cap / len
      dx *= f
      dy *= f
      dz *= f
    }
    out[k] = item[k] + dx
    out[k + 1] = item[k + 1] + dy
    out[k + 2] = item[k + 2] + dz
  }
  return out
}

/** `passes` steps of half-way averaging with the edge neighbours, over a per-vertex vec3 field. */
export function laplacian(field: Float32Array, tris: ArrayLike<number>, n: number, passes: number): Float32Array {
  if (passes <= 0) return field
  const deg = new Int32Array(n + 1)
  for (let t = 0; t + 2 < tris.length; t += 3)
    for (let i = 0; i < 3; i++) {
      const a = tris[t + i]
      if (a < n && tris[t + ((i + 1) % 3)] < n) deg[a + 1] += 2
    }
  for (let v = 0; v < n; v++) deg[v + 1] += deg[v]
  const nbr = new Int32Array(deg[n])
  const fill = deg.slice(0, n)
  for (let t = 0; t + 2 < tris.length; t += 3)
    for (let i = 0; i < 3; i++) {
      const a = tris[t + i], b = tris[t + ((i + 1) % 3)]
      if (a >= n || b >= n) continue
      nbr[fill[a]++] = b
      nbr[fill[b]++] = a
    }
  let cur = field
  for (let pass = 0; pass < passes; pass++) {
    const next = new Float32Array(cur.length)
    for (let v = 0; v < n; v++) {
      const s = deg[v], e = deg[v + 1]
      const k = v * 3
      if (s === e) {
        next[k] = cur[k]
        next[k + 1] = cur[k + 1]
        next[k + 2] = cur[k + 2]
        continue
      }
      let x = 0, y = 0, z = 0
      for (let i = s; i < e; i++) {
        const u = nbr[i] * 3
        x += cur[u]
        y += cur[u + 1]
        z += cur[u + 2]
      }
      const inv = 0.5 / (e - s)
      next[k] = cur[k] * 0.5 + x * inv
      next[k + 1] = cur[k + 1] * 0.5 + y * inv
      next[k + 2] = cur[k + 2] * 0.5 + z * inv
    }
    cur = next
  }
  return cur
}

export interface LimbBox {
  /** Origin and orthonormal axes (columns) of the box frame. */
  origin: V3
  axes: [V3, V3, V3]
  /** Per axis: source low/high, target low/high. */
  range: [number, number, number, number][]
}

/** The 2nd and 98th percentile of `values`. */
function spread(values: number[]): [number, number] {
  values.sort((a, b) => a - b)
  const at = (q: number) => values[Math.min(values.length - 1, Math.max(0, Math.round(q * (values.length - 1))))]
  return [at(0.02), at(0.98)]
}

/**
 * Maps the source base's limb onto the target body's limb axis by axis, in a frame along the
 * target limb: length, width and height each take the target's. A shoe needs it because it skips
 * the shape correction, and Genesis 9's ankle sits 2 cm lower than Genesis 8's.
 * Null when either side has too few vertices on the limb.
 */
export function limbBox(
  frameDir: V3,
  origin: V3,
  source: Float32Array,
  sourceOn: (v: number) => boolean,
  target: Float32Array,
  targetOn: (v: number) => boolean,
): LimbBox | null {
  const axes = frame(frameDir, [0, 1, 0])
  if (!axes) return null
  const project = (pos: Float32Array, on: (v: number) => boolean) => {
    const cols: number[][] = [[], [], []]
    for (let v = 0; v < pos.length / 3; v++) {
      if (!on(v)) continue
      const d: V3 = [pos[v * 3] - origin[0], pos[v * 3 + 1] - origin[1], pos[v * 3 + 2] - origin[2]]
      for (let a = 0; a < 3; a++) cols[a].push(d[0] * axes[a][0] + d[1] * axes[a][1] + d[2] * axes[a][2])
    }
    return cols
  }
  const s = project(source, sourceOn)
  const t = project(target, targetOn)
  if (s[0].length < 20 || t[0].length < 20) return null
  const range = [0, 1, 2].map((a) => [...spread(s[a]), ...spread(t[a])] as [number, number, number, number])
  return { origin, axes, range }
}

/** `p` through `box`, moved by `weight` of the way. Scale per axis stays within 0.7–1.4. */
export function applyLimbBox(box: LimbBox, positions: Float32Array, weight: (v: number) => number): Float32Array {
  const out = positions.slice()
  const { origin, axes, range } = box
  for (let v = 0; v < positions.length / 3; v++) {
    const w = weight(v)
    if (w <= 0) continue
    const d: V3 = [positions[v * 3] - origin[0], positions[v * 3 + 1] - origin[1], positions[v * 3 + 2] - origin[2]]
    for (let a = 0; a < 3; a++) {
      const [slo, shi, tlo, thi] = range[a]
      const u = d[0] * axes[a][0] + d[1] * axes[a][1] + d[2] * axes[a][2]
      const scale = Math.min(1.4, Math.max(0.7, (thi - tlo) / Math.max(shi - slo, 1e-6)))
      const mid = (slo + shi) / 2
      const moved = (tlo + thi) / 2 + (u - mid) * scale
      for (let c = 0; c < 3; c++) out[v * 3 + c] += w * (moved - u) * axes[a][c]
    }
  }
  return out
}
