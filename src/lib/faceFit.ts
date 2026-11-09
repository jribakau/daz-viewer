// The face's own points, fitted with the figure's expression units (docs/face-capture.md). MediaPipe's
// 52 values come from a small network that reads 146 of its 478 points in 2D, and it misses faces its
// points show plainly: an angry brow pulled down, a nose wrinkled, a frown's corners. This reads the
// points themselves. Each unit's movement of the points was measured once, offline, on a rendered
// Genesis 9 face (scripts/face-units.py writes public/models/face_units.json); a face is the resting
// face plus the units' movements that best make its points, each unit 0 to 1. Pure.

export type Vec3 = [number, number, number]

/** The measured units: what scripts/face-units.py writes. */
export interface FaceUnits {
  version: 1
  /** The steady points the face is aligned by (MediaPipe's own Procrustes basis), their weights and where they sit on the reference face: ids.length × 3. */
  basis: { ids: number[]; weights: number[]; points: number[] }
  /** The points the fit reads, by MediaPipe's index. */
  ids: number[]
  /** A resting face's points, aligned (the characters' average): ids.length × 3. */
  rest: number[]
  /** How much a point's depth counts against its x and y: the tracker's depth is the weakest. */
  depthWeight: number
  /**
   * Each unit's name (the tracker's value it stands for, or one of the figure's units ARKit lacks),
   * its movement of the points at 1 (ids.length × 3), and what using it costs against the others: a
   * unit faces seldom make in earnest (a funnel, a dimple) costs more, so it doesn't stand in for a
   * common one whose movement looks alike.
   */
  units: { name: string; delta: number[]; cost: number }[]
  /**
   * Ways resting faces differ (across characters), one standard deviation each, fitted beside the
   * units when the person's own resting face isn't known, so a long chin isn't read as an open
   * jaw: ids.length × 3 each.
   */
  shapes: number[][]
  /** How far a face shape may go, in standard deviations, and how much going there costs against a unit. */
  shapeLimit: number
  shapeCost: number
  /** What every unit's use costs, against the points it explains (a lean fit leaves noise alone). */
  unitCost: number
  /** How much a unit's two sides differing costs, against their own size: faces are mostly even. */
  sideTie: number
  /**
   * How far a unit may go in the fit: past 1, since a person's strongest faces go further than the
   * figure's units (an angry brow drops about twice as far as Genesis 9's brow-down at 1); the
   * figure's dials stop at their own limits.
   */
  unitLimit: number
}

/** A point as the tracker gives it: x and y over the image's width and height, z over its width. */
export interface TrackedPoint {
  x: number
  y: number
  z: number
}

/** The face's points, aligned onto the reference face: the fit's points (ids.length × 3), or null when there are too few. */
export function alignedPoints(units: FaceUnits, points: readonly TrackedPoint[], width: number, height: number): Float64Array | null {
  const { basis } = units
  if (points.length < 468) return null
  // the image's axes as the reference face has them: y up, z toward the camera
  const at = (i: number): Vec3 => [points[i].x * width, -points[i].y * height, -points[i].z * width]
  const from = basis.ids.map(at)
  const onto = basis.ids.map((_, k): Vec3 => [basis.points[k * 3], basis.points[k * 3 + 1], basis.points[k * 3 + 2]])
  const t = similarityOnto(from, onto, basis.weights)
  const out = new Float64Array(units.ids.length * 3)
  units.ids.forEach((id, k) => {
    const p = applySimilarity(t, at(id))
    out[k * 3] = p[0]
    out[k * 3 + 1] = p[1]
    out[k * 3 + 2] = p[2]
  })
  return out
}

/**
 * Fits the units to a face's aligned points. Each frame reads what the units must add to a resting
 * face to make the points: the person's own resting face when it is known (their neutral, from the
 * camera), otherwise an average one beside the ways faces differ at rest.
 */
export class FaceFitter {
  readonly names: string[]
  readonly #K: number
  readonly #P: number
  readonly #n: number
  // the columns, weighted (depth less): (K + P) × n
  readonly #M: Float64Array
  readonly #weight: Float64Array
  readonly #rest: Float64Array
  // MᵀM, with and without the face shapes' columns
  readonly #A: Float64Array
  readonly #lambda: Float64Array
  readonly #mu: Float64Array
  readonly #lo: Float64Array
  readonly #hiShapes: Float64Array
  readonly #hiFixed: Float64Array
  readonly #hi: Float64Array
  #last: Float64Array

  constructor(readonly units: FaceUnits) {
    this.names = units.units.map((u) => u.name)
    const K = (this.#K = units.units.length)
    const P = (this.#P = units.shapes.length)
    const n = (this.#n = units.ids.length * 3)
    this.#weight = new Float64Array(n).map((_, i) => (i % 3 === 2 ? Math.sqrt(units.depthWeight) : 1))
    this.#rest = Float64Array.from(units.rest)
    const cols = [...units.units.map((u) => u.delta), ...units.shapes]
    const M = (this.#M = new Float64Array((K + P) * n))
    cols.forEach((c, k) => {
      for (let i = 0; i < n; i++) M[k * n + i] = c[i] * this.#weight[i]
    })
    const A = (this.#A = new Float64Array((K + P) * (K + P)))
    for (let a = 0; a < K + P; a++)
      for (let b = a; b < K + P; b++) {
        let s = 0
        for (let i = 0; i < n; i++) s += M[a * n + i] * M[b * n + i]
        A[a * (K + P) + b] = A[b * (K + P) + a] = s
      }
    // a unit's cost is a share of the average unit's own size; a face shape's, a share of its own
    let trace = 0
    for (let k = 0; k < K; k++) trace += A[k * (K + P) + k]
    this.#lambda = new Float64Array(K + P).map((_, k) => (k < K ? 0 : units.shapeCost * A[k * (K + P) + k]))
    this.#mu = new Float64Array(K + P).map((_, k) => (k < K ? (units.unitCost * units.units[k].cost * trace) / K : 0))
    // a pair's sides tied: sideTie·(wLeft − wRight)², scaled by the pair's size
    this.names.forEach((name, i) => {
      const j = name.endsWith('Left') ? this.names.indexOf(`${name.slice(0, -4)}Right`) : -1
      if (j < 0) return
      const g = (units.sideTie * (A[i * (K + P) + i] + A[j * (K + P) + j])) / 2
      A[i * (K + P) + i] += g
      A[j * (K + P) + j] += g
      A[i * (K + P) + j] -= g
      A[j * (K + P) + i] -= g
    })
    this.#lo = new Float64Array(K + P).map((_, k) => (k < K ? 0 : -units.shapeLimit))
    this.#hiShapes = new Float64Array(K + P).map((_, k) => (k < K ? units.unitLimit : units.shapeLimit))
    this.#hiFixed = new Float64Array(K + P).map((_, k) => (k < K ? units.unitLimit : 0))
    this.#hi = new Float64Array(K + P)
    this.#last = new Float64Array(K + P)
  }

  /**
   * The units for a face's aligned points (alignedPoints), each 0 to unitLimit, by name. `rest`: the
   * person's own resting face, aligned the same way, or null for the average one. `limits`: a lower
   * top for some units this frame (the jaw, when teeth show together).
   */
  fit(points: Float64Array, rest: Float64Array | null = null, limits: Record<string, number> = {}): Record<string, number> {
    const K = this.#K
    const P = this.#P
    const n = this.#n
    const ref = rest ?? this.#rest
    const b = new Float64Array(K + P)
    for (let k = 0; k < K + P; k++) {
      let s = 0
      const col = k * n
      for (let i = 0; i < n; i++) s += this.#M[col + i] * (points[i] - ref[i]) * this.#weight[i]
      b[k] = s
    }
    const w = this.#last
    // the person's own resting face is their face shape: none to fit
    if (rest) for (let k = K; k < K + P; k++) w[k] = 0
    const hi = this.#hi
    hi.set(rest ? this.#hiFixed : this.#hiShapes)
    for (const [name, top] of Object.entries(limits)) {
      const k = this.names.indexOf(name)
      if (k >= 0) hi[k] = Math.max(0, Math.min(hi[k], top))
    }
    for (let k = 0; k < K; k++) w[k] = Math.min(w[k], hi[k])
    boundedLeastSquares(this.#A, b, this.#lambda, this.#mu, this.#lo, hi, w)
    const out: Record<string, number> = {}
    for (let k = 0; k < K; k++) out[this.names[k]] = Math.round(w[k] * 1e4) / 1e4
    return out
  }

  /** Forgets the last face: the next fit starts from nothing (a new photo, a new camera). */
  reset() {
    this.#last.fill(0)
  }
}

/** A rigid move, a turn and a scale: p ↦ s·R·(p − from) + to. */
export interface Similarity {
  scale: number
  /** Row by row. */
  rotation: number[]
  from: Vec3
  to: Vec3
}

/**
 * The move, turn and scale that best puts `points` onto `onto` (each point weighted): Horn's
 * closed form by unit quaternions (1987), which never mirrors.
 */
export function similarityOnto(points: readonly Vec3[], onto: readonly Vec3[], weights: readonly number[]): Similarity {
  let wsum = 0
  const pc: Vec3 = [0, 0, 0]
  const qc: Vec3 = [0, 0, 0]
  for (let i = 0; i < points.length; i++) {
    const w = weights[i]
    wsum += w
    for (let k = 0; k < 3; k++) {
      pc[k] += w * points[i][k]
      qc[k] += w * onto[i][k]
    }
  }
  for (let k = 0; k < 3; k++) {
    pc[k] /= wsum
    qc[k] /= wsum
  }
  // S[a][b] = Σ w · p'_a · q'_b, and the points' own spread
  const S = [
    [0, 0, 0],
    [0, 0, 0],
    [0, 0, 0],
  ]
  let spread = 0
  for (let i = 0; i < points.length; i++) {
    const w = weights[i]
    const p = [points[i][0] - pc[0], points[i][1] - pc[1], points[i][2] - pc[2]]
    const q = [onto[i][0] - qc[0], onto[i][1] - qc[1], onto[i][2] - qc[2]]
    spread += w * (p[0] * p[0] + p[1] * p[1] + p[2] * p[2])
    for (let a = 0; a < 3; a++) for (let b = 0; b < 3; b++) S[a][b] += w * p[a] * q[b]
  }
  const [[xx, xy, xz], [yx, yy, yz], [zx, zy, zz]] = S
  const N = [
    [xx + yy + zz, yz - zy, zx - xz, xy - yx],
    [yz - zy, xx - yy - zz, xy + yx, zx + xz],
    [zx - xz, xy + yx, -xx + yy - zz, yz + zy],
    [xy - yx, zx + xz, yz + zy, -xx - yy + zz],
  ]
  const [w, x, y, z] = largestEigenvector(N)
  const R = [
    w * w + x * x - y * y - z * z,
    2 * (x * y - w * z),
    2 * (x * z + w * y),
    2 * (x * y + w * z),
    w * w - x * x + y * y - z * z,
    2 * (y * z - w * x),
    2 * (x * z - w * y),
    2 * (y * z + w * x),
    w * w - x * x - y * y + z * z,
  ]
  // the scale that best fits once turned: Σ w q'·R p' over Σ w |p'|²
  let fit = 0
  for (let a = 0; a < 3; a++) for (let b = 0; b < 3; b++) fit += R[a * 3 + b] * S[b][a]
  return { scale: spread > 0 ? fit / spread : 1, rotation: R, from: pc, to: qc }
}

export function applySimilarity(t: Similarity, p: readonly number[]): Vec3 {
  const d = [p[0] - t.from[0], p[1] - t.from[1], p[2] - t.from[2]]
  const R = t.rotation
  return [
    t.scale * (R[0] * d[0] + R[1] * d[1] + R[2] * d[2]) + t.to[0],
    t.scale * (R[3] * d[0] + R[4] * d[1] + R[5] * d[2]) + t.to[1],
    t.scale * (R[6] * d[0] + R[7] * d[1] + R[8] * d[2]) + t.to[2],
  ]
}

/** The eigenvector of a symmetric matrix's largest eigenvalue, by Jacobi rotations. */
export function largestEigenvector(m: readonly (readonly number[])[]): number[] {
  const n = m.length
  const a = m.map((row) => [...row])
  const v: number[][] = a.map((_, i) => a.map((_, j) => (i === j ? 1 : 0)))
  for (let sweep = 0; sweep < 50; sweep++) {
    let off = 0
    for (let p = 0; p < n; p++) for (let q = p + 1; q < n; q++) off += a[p][q] * a[p][q]
    if (off < 1e-22) break
    for (let p = 0; p < n; p++)
      for (let q = p + 1; q < n; q++) {
        if (Math.abs(a[p][q]) < 1e-300) continue
        const theta = (a[q][q] - a[p][p]) / (2 * a[p][q])
        const t = Math.sign(theta || 1) / (Math.abs(theta) + Math.sqrt(theta * theta + 1))
        const c = 1 / Math.sqrt(t * t + 1)
        const s = t * c
        for (let k = 0; k < n; k++) {
          const akp = a[k][p]
          const akq = a[k][q]
          a[k][p] = c * akp - s * akq
          a[k][q] = s * akp + c * akq
        }
        for (let k = 0; k < n; k++) {
          const apk = a[p][k]
          const aqk = a[q][k]
          a[p][k] = c * apk - s * aqk
          a[q][k] = s * apk + c * aqk
        }
        for (let k = 0; k < n; k++) {
          const vkp = v[k][p]
          const vkq = v[k][q]
          v[k][p] = c * vkp - s * vkq
          v[k][q] = s * vkp + c * vkq
        }
      }
  }
  let best = 0
  for (let i = 1; i < n; i++) if (a[i][i] > a[best][best]) best = i
  return v.map((row) => row[best])
}

/**
 * The w within lo..hi that minimise ½wᵀAw − bᵀw + ½Σλw² + Σμw, by coordinate descent: each in turn
 * at its best with the others held, until none moves. A is K×K, row by row. `w` starts the search
 * (the last frame's fit) and is overwritten.
 */
export function boundedLeastSquares(
  A: Float64Array,
  b: Float64Array,
  lambda: Float64Array,
  mu: Float64Array,
  lo: Float64Array,
  hi: Float64Array,
  w: Float64Array,
  sweeps = 100,
): Float64Array {
  const K = b.length
  for (let sweep = 0; sweep < sweeps; sweep++) {
    let moved = 0
    for (let k = 0; k < K; k++) {
      let r = b[k] - mu[k]
      const row = k * K
      for (let j = 0; j < K; j++) if (j !== k) r -= A[row + j] * w[j]
      const v = Math.min(hi[k], Math.max(lo[k], r / (A[row + k] + lambda[k])))
      moved = Math.max(moved, Math.abs(v - w[k]))
      w[k] = v
    }
    if (moved < 1e-5) break
  }
  return w
}

// Between the lips, three lines from the upper lip's inside edge to the lower one's (MediaPipe's
// points), and the lips' own middles to judge brightness by.
const MOUTH_LINES: readonly (readonly [number, number])[] = [
  [82, 87],
  [13, 14],
  [312, 317],
]
const LIP_MIDDLES = [0, 17, 37, 267, 84, 314]

/**
 * How much of the gap between the lips is the mouth's dark inside rather than teeth or lips: 0 when
 * the teeth show together (an angry snarl) or the lips are shut, near 1 when the jaw hangs open. A
 * photo can't tell a long chin from a dropped jaw by the points alone; the teeth can. `lum(x, y)`:
 * the image's brightness, 0 to 1, at a pixel.
 */
export function mouthDarkShare(points: readonly TrackedPoint[], width: number, height: number, lum: (x: number, y: number) => number): number {
  const px = (i: number) => [points[i].x * width, points[i].y * height]
  const lips = median(LIP_MIDDLES.map((i) => lum(px(i)[0], px(i)[1])))
  let dark = 0
  let samples = 0
  for (const [a, b] of MOUTH_LINES) {
    const [ax, ay] = px(a)
    const [bx, by] = px(b)
    // the line's middle, clear of the lips' edges
    for (let s = 0; s <= 16; s++) {
      const t = 0.1 + (0.8 * s) / 16
      if (lum(ax + t * (bx - ax), ay + t * (by - ay)) < 0.6 * lips) dark++
      samples++
    }
  }
  return dark / samples
}

/** The gap between the lips' inner edges at the middle, on the aligned face (alignedPoints' units), or null when the fit doesn't read those points. */
export function lipGap(units: FaceUnits, aligned: Float64Array): number | null {
  const up = units.ids.indexOf(13)
  const lo = units.ids.indexOf(14)
  if (up < 0 || lo < 0) return null
  return Math.max(0, aligned[up * 3 + 1] - aligned[lo * 3 + 1])
}

/** How far Genesis 9's jaw at 1 parts the lips at the middle, on the aligned face, by its measured unit. */
export function jawGapOf(units: FaceUnits): number | null {
  const jaw = units.units.find((u) => u.name === 'jawOpen')
  const up = units.ids.indexOf(13)
  const lo = units.ids.indexOf(14)
  if (!jaw || up < 0 || lo < 0) return null
  const gap = jaw.delta[up * 3 + 1] - jaw.delta[lo * 3 + 1]
  return gap > 0 ? gap : null
}

/**
 * The jaw's top this frame: what the dark gap between the teeth allows, for a gap between the lips
 * of `gap` and a jaw that parts them by `jawGap` at 1. A little more is let through for the lips' own give.
 */
export function jawLimit(darkShare: number, gap: number, jawGap: number): number {
  return 0.1 + (1.2 * darkShare * gap) / jawGap
}

function median(v: number[]): number {
  const s = [...v].sort((a, b) => a - b)
  return s.length % 2 ? s[(s.length - 1) / 2] : (s[s.length / 2 - 1] + s[s.length / 2]) / 2
}
