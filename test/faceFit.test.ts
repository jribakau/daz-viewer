import { describe, expect, it } from 'vitest'
import { readFileSync } from 'node:fs'
import { join } from 'node:path'
import { FACE_DIALS } from '../src/lib/faceCapture'
import { alignedPoints, applySimilarity, boundedLeastSquares, FaceFitter, jawLimit, largestEigenvector, mouthDarkShare, similarityOnto, type FaceUnits, type Vec3 } from '../src/lib/faceFit'

const rotY = (deg: number, p: Vec3): Vec3 => {
  const a = (deg * Math.PI) / 180
  return [Math.cos(a) * p[0] + Math.sin(a) * p[2], p[1], -Math.sin(a) * p[0] + Math.cos(a) * p[2]]
}

describe('largestEigenvector', () => {
  it("finds a symmetric matrix's leading direction", () => {
    const v = largestEigenvector([
      [2, 1, 0, 0],
      [1, 2, 0, 0],
      [0, 0, 1, 0],
      [0, 0, 0, -3],
    ])
    expect(Math.abs(v[0])).toBeCloseTo(Math.SQRT1_2, 6)
    expect(Math.abs(v[1])).toBeCloseTo(Math.SQRT1_2, 6)
    expect(v[0] * v[1]).toBeGreaterThan(0)
    expect(Math.abs(v[2]) + Math.abs(v[3])).toBeLessThan(1e-9)
  })
})

describe('similarityOnto', () => {
  const shape: Vec3[] = [
    [0, 0, 0],
    [1, 0, 0],
    [0, 2, 0],
    [0, 0, 3],
    [1, 1, 1],
  ]
  it('undoes a turn, a scale and a move', () => {
    const moved = shape.map((p) => rotY(30, p).map((x, k) => 2.5 * x + [4, -1, 7][k]) as Vec3)
    const t = similarityOnto(moved, shape, [1, 1, 1, 1, 1])
    expect(t.scale).toBeCloseTo(1 / 2.5, 6)
    moved.forEach((p, i) => applySimilarity(t, p).forEach((x, k) => expect(x).toBeCloseTo(shape[i][k], 6)))
  })
  it('never mirrors: a mirrored shape gets the nearest turn, not a reflection', () => {
    const mirrored = shape.map(([x, y, z]): Vec3 => [-x, y, z])
    const t = similarityOnto(mirrored, shape, [1, 1, 1, 1, 1])
    const R = t.rotation
    const det = R[0] * (R[4] * R[8] - R[5] * R[7]) - R[1] * (R[3] * R[8] - R[5] * R[6]) + R[2] * (R[3] * R[7] - R[4] * R[6])
    expect(det).toBeCloseTo(1, 6)
  })
})

describe('boundedLeastSquares', () => {
  it('solves within the bounds and holds a value at its bound', () => {
    // two columns, the target is 2·c0 − 1·c1: the second is held at 0, the first takes what it can
    const A = new Float64Array([1, 0, 0, 1])
    const b = new Float64Array([2, -1])
    const none = new Float64Array(2)
    const w = boundedLeastSquares(A, b, none, none, new Float64Array([0, 0]), new Float64Array([1.5, 1.5]), new Float64Array(2))
    expect(w[0]).toBeCloseTo(1.5, 9)
    expect(w[1]).toBe(0)
  })
  it('shares between correlated columns', () => {
    const A = new Float64Array([2, 1, 1, 2])
    const b = new Float64Array([3, 3]) // w = (1, 1)
    const none = new Float64Array(2)
    const w = boundedLeastSquares(A, b, none, none, new Float64Array(2), new Float64Array([5, 5]), new Float64Array(2))
    expect(w[0]).toBeCloseTo(1, 4)
    expect(w[1]).toBeCloseTo(1, 4)
  })
})

// a tiny face: 468 points on a lattice, the basis its first few, two units that each move a point
function tinyUnits(): FaceUnits {
  const ids = Array.from({ length: 468 }, (_, i) => i)
  const rest = ids.flatMap((i) => [(i % 20) * 0.5, Math.floor(i / 20) * 0.5, ((i * 7) % 5) * 0.1])
  const basisIds = [0, 19, 200, 440, 467, 100]
  const delta = (point: number, d: Vec3) => ids.flatMap((i) => (i === point ? d : [0, 0, 0]))
  return {
    version: 1,
    basis: { ids: basisIds, weights: basisIds.map(() => 1), points: basisIds.flatMap((i) => rest.slice(i * 3, i * 3 + 3)) },
    ids,
    rest,
    depthWeight: 0.3,
    units: [
      { name: 'browDownLeft', delta: delta(300, [0, -0.2, 0]), cost: 1 },
      { name: 'mouthSmileLeft', delta: delta(301, [0.3, 0.3, 0]), cost: 1 },
    ],
    shapes: [],
    shapeLimit: 3,
    shapeCost: 1,
    unitCost: 0,
    sideTie: 0,
    unitLimit: 2,
  }
}

describe('FaceFitter', () => {
  it('reads the units back from a face that is the rest plus them, seen turned, scaled and moved', () => {
    const u = tinyUnits()
    const face = u.rest.slice()
    face[300 * 3 + 1] += -0.2 * 0.6
    face[301 * 3] += 0.3 * 0.25
    face[301 * 3 + 1] += 0.3 * 0.25
    // the tracker's view: x and y over a 400-pixel image, y down, z toward the camera negative
    const seen = Array.from({ length: 478 }, (_, i) => {
      const p = rotY(10, i < 468 ? (face.slice(i * 3, i * 3 + 3) as Vec3) : [0, 0, 0])
      return { x: (p[0] * 3 + 50) / 400, y: (-p[1] * 3 + 60) / 400, z: (-p[2] * 3) / 400 }
    })
    const points = alignedPoints(u, seen, 400, 400)!
    const fit = new FaceFitter(u).fit(points)
    expect(fit.browDownLeft).toBeCloseTo(0.6, 2)
    expect(fit.mouthSmileLeft).toBeCloseTo(0.25, 2)
  })
  it("reads from the person's own resting face when it is known", () => {
    const u = tinyUnits()
    const fitter = new FaceFitter(u)
    const own = Float64Array.from(u.rest, (v, i) => v + (i === 300 * 3 + 1 ? -0.1 : 0))
    const face = own.slice()
    face[300 * 3 + 1] += -0.2 * 0.5
    expect(fitter.fit(own, own).browDownLeft).toBe(0)
    expect(fitter.fit(face, own).browDownLeft).toBeCloseTo(0.5, 4)
    // against the average face the same brow reads lower still
    fitter.reset()
    expect(fitter.fit(face).browDownLeft).toBeCloseTo(1, 4)
  })
})

describe('mouthDarkShare', () => {
  // a face whose lips are 40 pixels apart at the middle lines, the lips 0.5 bright
  const points = Array.from({ length: 478 }, () => ({ x: 0.5, y: 0.5, z: 0 }))
  const put = (i: number, x: number, y: number) => (points[i] = { x: x / 400, y: y / 400, z: 0 })
  for (const [a, b, x] of [
    [82, 87, 180],
    [13, 14, 200],
    [312, 317, 220],
  ])
    put(a, x, 180), put(b, x, 220)
  for (const [i, y] of [
    [0, 170],
    [17, 230],
    [37, 172],
    [267, 172],
    [84, 228],
    [314, 228],
  ])
    put(i, 200, y)
  const lips = (y: number) => y < 178 || y > 222
  it('is 0 for teeth together: bright from lip to lip', () => {
    expect(mouthDarkShare(points, 400, 400, (_, y) => (lips(y) ? 0.5 : 0.85))).toBe(0)
  })
  it('is most of the gap for a jaw hanging open', () => {
    expect(mouthDarkShare(points, 400, 400, (_, y) => (lips(y) ? 0.5 : 0.05))).toBeGreaterThan(0.9)
  })
  it('counts only the dark band between the teeth', () => {
    const share = mouthDarkShare(points, 400, 400, (_, y) => (lips(y) ? 0.5 : y > 196 && y < 206 ? 0.05 : 0.85))
    expect(share).toBeGreaterThan(0.15)
    expect(share).toBeLessThan(0.4)
  })
})

describe('jawLimit', () => {
  it('holds the jaw nearly shut when no dark shows between the teeth, and lets it open with the gap', () => {
    expect(jawLimit(0, 2, 3)).toBeCloseTo(0.1)
    expect(jawLimit(0.9, 3, 3)).toBeGreaterThan(1)
  })
})

describe('the measured units (public/models/face_units.json)', () => {
  const units = JSON.parse(readFileSync(join(process.cwd(), 'public', 'models', 'face_units.json'), 'utf8')) as FaceUnits
  const of = (name: string) => units.units.find((u) => u.name === name)!.delta
  it('reads the average resting face as rest', () => {
    const fit = new FaceFitter(units).fit(Float64Array.from(units.rest))
    expect(Math.max(...Object.values(fit))).toBeLessThan(0.05)
  })
  it('reads a half smile back as half a smile, and little else', () => {
    const face = Float64Array.from(units.rest, (v, i) => v + 0.5 * (of('mouthSmileLeft')[i] + of('mouthSmileRight')[i]))
    const fit = new FaceFitter(units).fit(face)
    expect(fit.mouthSmileLeft).toBeCloseTo(0.5, 1)
    expect(fit.mouthSmileRight).toBeCloseTo(0.5, 1)
    const others = Object.entries(fit).filter(([n]) => !n.startsWith('mouthSmile'))
    expect(Math.max(...others.map(([, v]) => v))).toBeLessThan(0.1)
  })
  it('holds the jaw where the teeth say', () => {
    const face = Float64Array.from(units.rest, (v, i) => v + 0.6 * of('jawOpen')[i])
    expect(new FaceFitter(units).fit(face).jawOpen).toBeCloseTo(0.6, 1)
    expect(new FaceFitter(units).fit(face, null, { jawOpen: 0.1 }).jawOpen).toBeLessThanOrEqual(0.1)
  })
  it("has a dial for every unit it fits on Genesis 9, but the eyes, which stay the network's", () => {
    const read = new Set(FACE_DIALS.genesis9.flatMap((d) => d.terms.map(([shape]) => shape)))
    expect(units.units.map((u) => u.name).filter((n) => !n.startsWith('eye') && !read.has(n))).toEqual([])
  })
})
