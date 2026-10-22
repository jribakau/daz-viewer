// Strand direction for hair cards. The rotation is checked against the renderer's own tangent
// frame (simpleCreateTangents, then B = cross(N, T) * handedness), not against an assumed axis:
// the shader stretches the highlight along (cos θ, -sin θ) in that frame.

import { describe, expect, it } from 'vitest'
import * as THREE from 'three/webgpu'
import { parseDsonSurface } from '../../src/lib/materials/parse/dson'
import { setSurface, type Surface } from '../../src/lib/materials/surface'
import { forGlb, forLive, toGltf } from '../../src/lib/rtx/gltf'
import {
  assignHairStrands,
  DEFAULT_GLOSSY_ANISOTROPY,
  estimateStrandDirection,
  acrossStrand,
  anisotropyRotationOf,
  inheritStrand,
  STRAND_CONFIDENCE,
  strandStrength,
  type StrandMesh,
} from '../../src/lib/rtx/hairAnisotropy'
import { liveMaterial } from '../../src/lib/rtx/material'
import { channels, stubTextures } from '../materials/describe'

type Vec3 = [number, number, number]
type Vec2 = [number, number]

const sub = (a: Vec3, b: Vec3): Vec3 => [a[0] - b[0], a[1] - b[1], a[2] - b[2]]
const scale = (a: Vec3, s: number): Vec3 => [a[0] * s, a[1] * s, a[2] * s]
const dot = (a: Vec3, b: Vec3) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
const cross = (a: Vec3, b: Vec3): Vec3 => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]

/** The frame the renderer builds for one triangle. A copy of simpleCreateTangents, on purpose. */
function rendererFrame(p0: Vec3, p1: Vec3, p2: Vec3, uv0: Vec2, uv1: Vec2, uv2: Vec2) {
  const e1 = sub(p1, p0)
  const e2 = sub(p2, p0)
  const n = scale(cross(e1, e2), 1 / Math.hypot(...cross(e1, e2)))
  const d1x = uv1[0] - uv0[0], d1y = uv1[1] - uv0[1]
  const d2x = uv2[0] - uv0[0], d2y = uv2[1] - uv0[1]
  const f = 1 / (d1x * d2y - d2x * d1y)
  const tangent = scale(sub(scale(e1, d2y), scale(e2, d1y)), f)
  const bitangent = scale(sub(scale(e1, d2x), scale(e2, d1x)), f)
  const w = dot(cross(tangent, bitangent), n) > 0 ? 1 : -1
  const ortho = sub(tangent, scale(n, dot(n, tangent)))
  const t = scale(ortho, 1 / Math.hypot(...ortho))
  return { t, b: scale(cross(n, t), w) }
}

/** |sin| of the angle between the shader's direction and `edge` in `frame`. 0 is parallel. */
function misalignment(rotation: number, edge: Vec3, frame: { t: Vec3; b: Vec3 }) {
  const dx = Math.cos(rotation)
  const dy = -Math.sin(rotation)
  const tx = dot(edge, frame.t)
  const ty = dot(edge, frame.b)
  return Math.abs(dx * ty - dy * tx) / Math.hypot(tx, ty)
}

function mesh(position: number[], uv: number[], index: number[]): StrandMesh {
  return { position: Float32Array.from(position), uv: Float32Array.from(uv), index: Uint32Array.from(index), ranges: null }
}

/** A thin triangle whose long edge runs from a to b. */
function sliver(ax: number, ay: number, bx: number, by: number, u0: number, v0: number, u1: number, v1: number) {
  const mx = (ax + bx) / 2
  const my = (ay + by) / 2
  const dx = bx - ax
  const dy = by - ay
  const len = Math.hypot(dx, dy)
  return {
    pos: [ax, ay, 0, bx, by, 0, mx - (dy / len) * 0.08, my + (dx / len) * 0.08, 0],
    uv: [u0, v0, u1, v1, (u0 + u1) / 2 + 0.02, (v0 + v1) / 2 + 0.02],
  }
}

function join(tris: { pos: number[]; uv: number[] }[]): StrandMesh {
  const position: number[] = []
  const uv: number[] = []
  const index: number[] = []
  for (const tri of tris) {
    const base = position.length / 3
    position.push(...tri.pos)
    uv.push(...tri.uv)
    index.push(base, base + 1, base + 2)
  }
  return mesh(position, uv, index)
}

/** A quad split into two triangles. The diagonal is the shared edge. */
function quad(width: number, length: number, along: 'u' | 'v'): StrandMesh {
  // along V: the long edges run in Y and in V. along U: in X and in U.
  const position = along === 'v' ? [0, 0, 0, width, 0, 0, width, length, 0, 0, length, 0] : [0, 0, 0, length, 0, 0, length, width, 0, 0, width, 0]
  const uv = along === 'v' ? [0, 0, 1, 0, 1, 1, 0, 1] : [0, 0, 1, 0, 1, 1, 0, 1]
  return mesh(position, uv, [0, 1, 2, 0, 2, 3])
}

function longEdge(part: StrandMesh, a: number, b: number): { edge: Vec3; frame: { t: Vec3; b: Vec3 } } {
  const p = (i: number): Vec3 => [part.position[i * 3], part.position[i * 3 + 1], part.position[i * 3 + 2]]
  const uv = (i: number): Vec2 => [part.uv[i * 2], part.uv[i * 2 + 1]]
  const index = part.index!
  return {
    edge: sub(p(b), p(a)),
    frame: rendererFrame(p(index[0]), p(index[1]), p(index[2]), uv(index[0]), uv(index[1]), uv(index[2])),
  }
}

describe('strand direction', () => {
  it('follows a card running along V, not the diagonal of its quad', () => {
    const part = quad(1, 2, 'v')
    const got = estimateStrandDirection([part])
    expect(got).not.toBeNull()
    expect(got!.confidence).toBeGreaterThan(0.95)
    // the long side, vertices 0 and 3; the diagonal (0 to 2) is longer and must not win
    const { edge, frame } = longEdge(part, 0, 3)
    expect(misalignment(got!.rotation, edge, frame)).toBeLessThan(1e-4)
  })

  it('follows a card running along U', () => {
    const part = quad(1, 2, 'u')
    const got = estimateStrandDirection([part])
    const { edge, frame } = longEdge(part, 0, 1)
    expect(misalignment(got!.rotation, edge, frame)).toBeLessThan(1e-4)
  })

  it('matches the shader frame on a diagonal card', () => {
    const part = join([sliver(0, 0, 4, 2, 0, 0, 1, 0.5)])
    const got = estimateStrandDirection([part])
    const { edge, frame } = longEdge(part, 0, 1)
    expect(misalignment(got!.rotation, edge, frame)).toBeLessThan(1e-4)
  })

  it('treats opposite edges as one axis', () => {
    const part = join([sliver(0, 0, 0, 3, 0, 0, 0, 1), sliver(1, 0, 1, 3, 0, 1, 0, 0)])
    const got = estimateStrandDirection([part])
    expect(got!.confidence).toBeGreaterThan(0.95)
    const { edge, frame } = longEdge(part, 0, 1)
    expect(misalignment(got!.rotation, edge, frame)).toBeLessThan(1e-4)
  })

  it('takes the dominant axis of a 4:1 mix, at the confidence the gate uses', () => {
    const alongU = quad(0.4, 2, 'u')
    const got = estimateStrandDirection([alongU, quad(0.4, 2, 'u'), quad(0.4, 2, 'u'), quad(0.4, 2, 'u'), quad(0.4, 2, 'v')])
    expect(got).not.toBeNull()
    expect(got!.confidence).toBeGreaterThan(STRAND_CONFIDENCE)
    expect(got!.confidence).toBeCloseTo(0.8, 2)
    const { edge, frame } = longEdge(alongU, 0, 1)
    expect(misalignment(got!.rotation, edge, frame)).toBeLessThan(1e-4)
  })

  it('rejects a square and an even mix of two axes', () => {
    expect(estimateStrandDirection([quad(1, 1, 'u')])).toBeNull()
    const half = join([sliver(0, 0, 2, 0, 0, 0, 1, 0), sliver(0, 1, 0, 3, 0, 0, 0, 1)])
    expect(estimateStrandDirection([half])).toBeNull()
  })
})

function hair(over: Partial<Surface> = {}): Surface {
  return {
    name: 'Hair',
    kind: 'hair',
    shader: 'iray',
    base: { color: new THREE.Color(0.2, 0.1, 0.05), map: null },
    opacity: { value: 1, map: null },
    normal: null,
    bump: null,
    glossy: { weight: 1, reflectivity: 0.5, roughness: { value: 0.4, map: null } },
    dual: null,
    metallic: { value: 0, map: null },
    refraction: null,
    topCoat: null,
    emission: null,
    translucency: null,
    detail: null,
    makeup: null,
    ...over,
  }
}

function hairMaterial(surface: Surface) {
  const mat = new THREE.MeshStandardMaterial({ name: 'Hair' })
  setSurface(mat, surface)
  return mat
}

function geometryOf(part: StrandMesh) {
  const g = new THREE.BufferGeometry()
  g.setAttribute('position', new THREE.BufferAttribute(Float32Array.from(part.position), 3))
  g.setAttribute('uv', new THREE.BufferAttribute(Float32Array.from(part.uv), 2))
  if (part.index) g.setIndex(new THREE.BufferAttribute(Uint32Array.from(part.index), 1))
  return g
}

function cardMesh(part: StrandMesh, material: THREE.Material) {
  return new THREE.Mesh(geometryOf(part), material)
}

/** The same triangles with every corner its own vertex and no index, as an unindexed export has them. */
function unindexed(part: StrandMesh): StrandMesh {
  const index = part.index!
  const position: number[] = []
  const uv: number[] = []
  for (let k = 0; k < index.length; k++) {
    const i = index[k]
    position.push(part.position[i * 3], part.position[i * 3 + 1], part.position[i * 3 + 2])
    uv.push(part.uv[i * 2], part.uv[i * 2 + 1])
  }
  return { position: Float32Array.from(position), uv: Float32Array.from(uv), index: null, ranges: null }
}

/** The strand direction a material's anisotropy rotation was made from: a quarter turn back. */
const strandOf = (m: THREE.Material) => anisotropyRotationOf(m)! - Math.PI / 2

/** The α the renderer gives the anisotropy axis: lerp(roughness², 1, strength²). */
const acrossAlpha = (strength: number, roughness: number) => {
  const alpha = roughness * roughness
  return alpha + (1 - alpha) * strength * strength
}

const extOf = (m: { extensions?: unknown }) => (m.extensions as Record<string, unknown>).KHR_materials_anisotropy

/** Angle between two rotations as undirected axes. */
function axisGap(a: number, b: number) {
  let d = Math.abs(a - b) % Math.PI
  if (d > Math.PI / 2) d = Math.PI - d
  return d
}

describe('meshes the estimate reads', () => {
  it('finds the strand on a card split per triangle or left unindexed', () => {
    const part = quad(1, 2, 'v')
    const got = estimateStrandDirection([unindexed(part)])
    expect(got).not.toBeNull()
    const { edge, frame } = longEdge(part, 0, 3)
    expect(misalignment(got!.rotation, edge, frame)).toBeLessThan(1e-4)
  })

  it('finds it on a card doubled in place for its back side', () => {
    const part = quad(1, 2, 'v')
    const position = Array.from(part.position)
    const uv = Array.from(part.uv)
    const doubled = mesh([...position, ...position], [...uv, ...uv], [0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6])
    const got = estimateStrandDirection([doubled])
    expect(got).not.toBeNull()
    const { edge, frame } = longEdge(part, 0, 3)
    expect(misalignment(got!.rotation, edge, frame)).toBeLessThan(1e-4)
  })

  it('reads interleaved attributes through their accessors', () => {
    const part = quad(1, 2, 'v')
    const n = part.position.length / 3
    const data = new Float32Array(n * 8) // xyz, normal, uv
    for (let i = 0; i < n; i++) {
      data.set([part.position[i * 3], part.position[i * 3 + 1], part.position[i * 3 + 2], 0, 0, 1, part.uv[i * 2], part.uv[i * 2 + 1]], i * 8)
    }
    const buffer = new THREE.InterleavedBuffer(data, 8)
    const g = new THREE.BufferGeometry()
    g.setAttribute('position', new THREE.InterleavedBufferAttribute(buffer, 3, 0))
    g.setAttribute('uv', new THREE.InterleavedBufferAttribute(buffer, 2, 6))
    g.setIndex(Array.from(part.index!))
    const mat = hairMaterial(hair())
    assignHairStrands([new THREE.Mesh(g, mat)])
    const { edge, frame } = longEdge(part, 0, 3)
    expect(misalignment(strandOf(mat), edge, frame)).toBeLessThan(1e-4)
  })

  it('counts every triangle of a mesh with one material, whatever its groups say', () => {
    const g = geometryOf(quad(1, 2, 'v'))
    g.addGroup(0, 6, 2)
    const mat = hairMaterial(hair())
    assignHairStrands([new THREE.Mesh(g, mat)])
    expect(anisotropyRotationOf(mat)).toBeDefined()
  })

  it('measures again once the positions change', () => {
    const mat = hairMaterial(hair())
    const card = cardMesh(quad(1, 2, 'v'), mat)
    assignHairStrands([card])
    const before = anisotropyRotationOf(mat)!
    // turn the card a quarter in its plane: the same UVs, so the same rotation, but it is measured again
    const position = card.geometry.attributes.position as THREE.BufferAttribute
    for (let i = 0; i < position.count; i++) position.setXY(i, position.getY(i), -position.getX(i))
    // and stretch it across: the old long side is now the short one, so the strand turns a quarter
    for (let i = 0; i < position.count; i++) position.setX(i, position.getX(i) * 0.25)
    for (let i = 0; i < position.count; i++) position.setY(i, position.getY(i) * 4)
    position.needsUpdate = true
    assignHairStrands([card])
    expect(Math.abs(axisGap(anisotropyRotationOf(mat)!, before) - Math.PI / 2)).toBeLessThan(1e-4)
  })
})

describe('hair anisotropy on a material', () => {
  const tex = stubTextures()

  it('reads Glossy Anisotropy, and keeps a missing channel apart from zero', () => {
    const base = [
      ['Base Color', [0.3, 0.2, 0.1]],
      ['Glossy Roughness', 0.4],
    ] as [string, unknown][]
    expect(parseDsonSurface('Hair', channels(base), tex).glossyAnisotropy).toBeNull()
    expect(parseDsonSurface('Hair', channels([...base, ['Glossy Anisotropy', 0.7]]), tex).glossyAnisotropy).toBe(0.7)
    expect(parseDsonSurface('Hair', channels([...base, ['Glossy Anisotropy', 0]]), tex).glossyAnisotropy).toBe(0)
  })

  it('emits the extension only once a direction is known, and a live edit can clear it', () => {
    const s = parseDsonSurface('Hair', channels([['Base Color', [0.3, 0.2, 0.1]], ['Glossy Roughness', 0.4]]), tex)
    expect(toGltf(s, { target: 'rtx' }).extensions).not.toHaveProperty('KHR_materials_anisotropy')
    const strand = extOf(forGlb(toGltf(s, { target: 'rtx', anisotropyRotation: 0.3 }))) as { anisotropyStrength: number; anisotropyRotation: number }
    expect(strand.anisotropyRotation).toBe(0.3)
    expect(strand.anisotropyStrength).toBeGreaterThan(0)
    expect(extOf(forLive(toGltf(s, { target: 'rtx', anisotropyRotation: 0.3 })))).toEqual(strand)
    expect(extOf(forLive(toGltf(s, { target: 'rtx' })))).toBeNull()
  })

  it("turns the rotation to the spec's direction for other tools", () => {
    const rtx = extOf(toGltf(hair({ glossyAnisotropy: 0.7 }), { target: 'rtx', anisotropyRotation: 0.3 })) as { anisotropyStrength: number }
    expect(extOf(toGltf(hair({ glossyAnisotropy: 0.7 }), { target: 'file', anisotropyRotation: 0.3 }))).toEqual({
      anisotropyStrength: rtx.anisotropyStrength,
      anisotropyRotation: -0.3,
    })
  })

  it("roughens the across-strand axis as much as Iray: roughness / (1 - Glossy Anisotropy)", () => {
    // hair(): glossy roughness 0.4, no dual lobes, so the whole lobe is the glossy layer
    const strength = (over: Partial<Surface>) =>
      (extOf(toGltf(hair(over), { target: 'rtx', anisotropyRotation: 0 })) as { anisotropyStrength: number }).anisotropyStrength
    expect(acrossAlpha(strength({ glossyAnisotropy: 0.7 }), 0.4)).toBeCloseTo(0.16 / 0.3, 6)
    expect(acrossAlpha(strength({}), 0.4)).toBeCloseTo(0.16 / (1 - DEFAULT_GLOSSY_ANISOTROPY), 6)
    expect(toGltf(hair({ glossyAnisotropy: 0 }), { target: 'rtx', anisotropyRotation: 0 }).extensions).not.toHaveProperty('KHR_materials_anisotropy')
    // never past fully rough
    expect(strandStrength(hair({ glossyAnisotropy: 1 }), 0.4, 1)).toBeCloseTo(1, 6)
  })

  it('stretches only the share of the lobe that is the glossy layer', () => {
    // Noki Veil Fringe: roughness 0.2, Glossy Anisotropy 0.75, glossy layer 0.2 of a 0.45 lobe
    const noki = hair({ glossyAnisotropy: 0.75 })
    const across = acrossAlpha(strandStrength(noki, 0.2, 0.2 / 0.45)!, 0.2)
    expect(across).toBeCloseTo(0.04 * (1 + (0.2 / 0.45) * 3), 6)
    expect(across).toBeLessThan(0.1)
    expect(strandStrength(noki, 0.2, 0)).toBeNull()
  })

  it('writes the rotation across the strand, where the highlight band runs', () => {
    const part = quad(1, 2, 'v')
    const mat = hairMaterial(hair())
    assignHairStrands([cardMesh(part, mat)])
    const { edge, frame } = longEdge(part, 0, 3)
    // |sin| of 1: the anisotropy direction is perpendicular to the strand
    expect(misalignment(anisotropyRotationOf(mat)!, edge, frame)).toBeCloseTo(1, 4)
    expect(Math.abs(anisotropyRotationOf(mat)!)).toBeLessThanOrEqual(Math.PI / 2)
    expect(acrossStrand(Math.PI / 2)).toBeCloseTo(0, 12)
    expect(acrossStrand(-Math.PI / 2)).toBeCloseTo(0, 12)
  })

  it('measures each material at any strength, and forgets one whose cards stop agreeing', () => {
    const part = quad(1, 2, 'v')
    const round = hairMaterial(hair({ glossyAnisotropy: 0 }))
    assignHairStrands([cardMesh(part, round)])
    const { edge, frame } = longEdge(part, 0, 3)
    expect(misalignment(strandOf(round), edge, frame)).toBeLessThan(1e-4)
    assignHairStrands([cardMesh(quad(1, 1, 'u'), round)])
    expect(anisotropyRotationOf(round)).toBeUndefined()
  })

  it('lets every mesh of one material vote, and keeps two materials of one surface apart', () => {
    const surface = hair()
    const shared = hairMaterial(surface)
    const alongU = [0, 1, 2, 3].map(() => cardMesh(quad(0.4, 2, 'u'), shared))
    const other = hairMaterial(surface)
    assignHairStrands([...alongU, cardMesh(quad(0.4, 2, 'v'), shared), cardMesh(quad(0.4, 2, 'v'), other)])
    const u = longEdge(quad(0.4, 2, 'u'), 0, 1)
    expect(misalignment(strandOf(shared), u.edge, u.frame)).toBeLessThan(1e-4)
    const v = longEdge(quad(0.4, 2, 'v'), 0, 3)
    expect(misalignment(strandOf(other), v.edge, v.frame)).toBeLessThan(1e-4)
  })

  it('carries the direction to a preset that replaces the material on the same meshes', () => {
    const from = hairMaterial(hair({ glossyAnisotropy: 0 }))
    assignHairStrands([cardMesh(quad(1, 2, 'v'), from)])
    const to = hairMaterial(hair({ glossyAnisotropy: 0.6 }))
    inheritStrand(from, to)
    expect(anisotropyRotationOf(to)).toBe(anisotropyRotationOf(from))
    const live = liveMaterial(to) as { extensions?: unknown }
    expect(acrossAlpha((extOf(live) as { anisotropyStrength: number }).anisotropyStrength, 0.4)).toBeCloseTo(0.16 / 0.4, 6)
  })
})
