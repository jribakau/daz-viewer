// The settle on synthetic cages: pinning, stretch, contraction, a collider that sweeps through
// the cloth, and the bind-space inverse of a scaled bone blend.

import { describe, expect, it } from 'vitest'
import { BODY_LAYER, settle, type SettleMesh } from '../../src/lib/dforce/solver'
import { invertBlend } from '../../src/lib/dforce/skin'

function cloth(rest: number[], opts: Partial<SettleMesh> = {}): SettleMesh {
  const n = rest.length / 3
  const f = (v: number) => new Float32Array(n).fill(v)
  const posed = opts.posed ?? Float32Array.from(rest)
  return {
    rest: Float32Array.from(rest),
    posed,
    tris: opts.tris ?? new Uint32Array(),
    polyStart: opts.polyStart ?? new Int32Array([0, 2]),
    polyVerts: opts.polyVerts ?? new Int32Array([0, 1]),
    kind: 1,
    strength: opts.strength ?? f(1),
    stretch: opts.stretch ?? f(0.8),
    shear: f(0.2),
    bend: f(0.5),
    buckling: f(0.05),
    bucklingRatio: f(0.7),
    density: f(180),
    contraction: opts.contraction ?? f(1),
    damping: f(0.4),
    friction: f(0.4),
    offset: f(0.2),
    layer: new Int16Array(n),
    selfCollide: new Uint8Array(n).fill(1),
    collide: opts.collide ?? new Uint8Array(n).fill(1),
    visible: new Uint8Array(n).fill(1),
    gravity: opts.gravity ?? [0, -980, 0],
  }
}

describe('dForce settle', () => {
  it('hangs a free vertex from a pinned one', () => {
    const mesh = cloth([0, 0, 0, 10, 0, 0], { strength: Float32Array.from([0, 1]), stretch: Float32Array.from([0.8, 0.8]) })
    const [out] = settle([mesh], { substeps: 12, iterations: 8 })
    expect(out[0]).toBeCloseTo(0, 3)
    expect(out[1]).toBeCloseTo(0, 3)
    expect(out[4]).toBeLessThan(-1)
  })

  it('keeps a pinned vertex on the skinned point however many steps run', () => {
    const rest = [0, 5, 0, 0, 0, 0]
    const posed = Float32Array.from([1, 5, 0, 1, 0, 0])
    for (const substeps of [4, 40]) {
      const mesh = cloth(rest, { posed, strength: Float32Array.from([0, 1]), gravity: [0, 0, 0] })
      const [out] = settle([mesh], { substeps, iterations: 4 })
      expect(out[0]).toBeCloseTo(1, 3)
      expect(out[1]).toBeCloseTo(5, 3)
      expect(out[2]).toBeCloseTo(0, 3)
    }
  })

  it('stretches less as stretch stiffness rises', () => {
    const hang = (stretch: number) => {
      const mesh = cloth([0, 10, 0, 0, 0, 0], {
        strength: Float32Array.from([0, 1]),
        stretch: Float32Array.from([stretch, stretch]),
        gravity: [0, -980, 0],
      })
      const [out] = settle([mesh], { substeps: 16, iterations: 8 })
      return Math.hypot(out[3] - out[0], out[4] - out[1], out[5] - out[2])
    }
    const stiff = hang(0.95)
    const loose = hang(0.05)
    expect(stiff).toBeLessThan(12)
    expect(loose).toBeGreaterThan(stiff + 1)
  })

  it('shortens the rest length by the contraction ratio', () => {
    const mesh = cloth([0, 0, 0, 10, 0, 0], {
      strength: Float32Array.from([0, 1]),
      stretch: Float32Array.from([0.9, 0.9]),
      contraction: Float32Array.from([0.5, 0.5]),
      gravity: [0, 0, 0],
    })
    const [out] = settle([mesh], { substeps: 20, iterations: 8 })
    const length = Math.hypot(out[3] - out[0], out[4] - out[1], out[5] - out[2])
    expect(length).toBeGreaterThan(4)
    expect(length).toBeLessThan(7)
  })

  it('rides the outside of a collider that sweeps through it', () => {
    // wound so the normal points up: the particle starts on the outside
    const tri = (y: number) => new Float32Array([-20, y, -20, 0, y, 20, 20, y, -20])
    const plane = cloth([], {})
    plane.kind = 0
    plane.rest = tri(0)
    plane.posed = tri(3)
    plane.tris = new Uint32Array([0, 1, 2])
    plane.polyStart = new Int32Array([0, 3])
    plane.polyVerts = new Int32Array([0, 1, 2])
    plane.strength = new Float32Array(3)
    plane.collide = new Uint8Array(3).fill(1)
    plane.visible = new Uint8Array(3).fill(1)
    plane.layer = new Int16Array(3)
    plane.offset = new Float32Array(3).fill(0.2)
    plane.friction = new Float32Array(3).fill(0.4)
    const point = cloth([0, 1, 0], {
      gravity: [0, 0, 0],
      strength: Float32Array.from([1]),
      polyStart: new Int32Array([0]),
      polyVerts: new Int32Array(),
    })
    point.layer = new Int16Array([0])
    const [, clothOut] = settle([plane, point], { iterations: 4 })
    expect(clothOut[1]).toBeGreaterThan(3)
  })

  // a still body at y, normal up, on the figure's layer
  const body = (y: number, extra: number[] = [], extraTris: number[] = []) => {
    const rest = [-20, y, -20, 0, y, 20, 20, y, -20, ...extra]
    const mesh = cloth(rest, { tris: Uint32Array.from([0, 1, 2, ...extraTris]), polyStart: new Int32Array([0]), polyVerts: new Int32Array() })
    mesh.kind = 0
    mesh.layer.fill(BODY_LAYER)
    return mesh
  }
  const particle = (y: number, opts: Partial<SettleMesh> = {}) =>
    cloth([0, y, 0], { gravity: [0, 0, 0], polyStart: new Int32Array([0]), polyVerts: new Int32Array(), ...opts })

  it('moves a vertex that starts inside the body out to the gap', () => {
    const [, out] = settle([body(0), particle(-0.5)], { substeps: 8 })
    expect(out[1]).toBeCloseTo(0.2, 3)
  })

  it('takes inside from the nearest face, not one on the far side of a thin limb', () => {
    // a 1 cm slab: the top faces up, the bottom faces down; the vertex is just above the top
    const slab = body(0, [-20, -1, -20, 20, -1, -20, 0, -1, 20], [3, 4, 5])
    const [, out] = settle([slab, particle(0.5)], { substeps: 8 })
    expect(out[1]).toBeCloseTo(0.5, 3)
  })

  it('still simulates a surface with Collide off, through the body', () => {
    const [, out] = settle([body(0), particle(1, { gravity: [0, -980, 0], collide: new Uint8Array(1) })], { substeps: 8 })
    expect(out[1]).toBeLessThan(-1)
  })
})

describe('bind-space drape', () => {
  it('inverts a scaled blend instead of treating it as a rotation', () => {
    const delta = invertBlend([2, 0, 0], [2, 0, 0, 0, 1, 0, 0, 0, 1])
    expect(delta).not.toBeNull()
    expect(delta![0]).toBeCloseTo(1, 5)
    expect(delta![1]).toBeCloseTo(0, 5)
    expect(delta![2]).toBeCloseTo(0, 5)
  })

  it('leaves a collapsed joint undraped', () => {
    expect(invertBlend([1, 0, 0], [0, 0, 0, 0, 1, 0, 0, 0, 1])).toBeNull()
  })
})
