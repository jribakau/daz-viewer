// The strand direction of hair cards, for KHR_materials_anisotropy. The renderer already evaluates
// the extension: it builds a tangent per triangle the way simpleCreateTangents does (for every
// material that has the extension, normal map or not), takes the bitangent as cross(N, T) *
// tangent.w, and turns the anisotropy direction off that tangent by
//
//   direction = (cos θ, -sin θ)
//   T_aniso   = T * direction.x + B * direction.y
//
// The glTF spec and three.js turn the other way, (cos θ, sin θ), so a GLB for other tools gets -θ
// (toGltf). θ and θ+π are the same highlight.
//
// The roughness rises along that direction (roughness.x = lerp(roughness, 1, strength²) along
// T_aniso), which stretches the highlight along it. A fibre's highlight is a band across the
// strands: its normals turn around the fibre, not along it. So the direction written is across
// the strand. Along the strand, the 2026-10-22 export of Noki Veil Fringe smeared the shine down
// the hair and it read as matte. Hair-card UV layouts do not share an axis (some
// products run the strand along U, some along V, and one product does both on different
// materials), so θ is measured from the mesh. A quad's diagonal is longer than its sides and is the
// edge its two triangles share, so the strand is the longest of a triangle's least-shared edges.

import * as THREE from 'three/webgpu'
import { surfaceOf, type Surface } from '../materials/surface'

/** Kept when this share of the strand length lies within 20° of one direction. */
export const STRAND_CONFIDENCE = 0.7
/** Glossy Anisotropy for a hair material that has no such channel, once its cards agree. */
export const DEFAULT_GLOSSY_ANISOTROPY = 0.75

const AGREE = (20 * Math.PI) / 180
/** The longest edge has to beat the next by this much, or the polygon is not a card. */
const EDGE_RATIO = 1.25
/** Vertices closer than this share of the mesh's size are one vertex when edges are matched. */
const WELD = 1e-6

/** Positions and UVs of one mesh, and the index ranges of one material on it. */
export interface StrandMesh {
  /** xyz per vertex, packed. */
  position: ArrayLike<number>
  /** uv per vertex, packed. */
  uv: ArrayLike<number>
  index: ArrayLike<number> | null
  /** Index-buffer ranges. Null is the whole mesh. */
  ranges: { start: number; count: number }[] | null
}

export interface StrandEstimate {
  /** Radians, the renderer's anisotropyRotation. An axis: θ and θ+π match. */
  rotation: number
  /** Share of the strand length within 20° of `rotation`. */
  confidence: number
}

type Vec3 = [number, number, number]

const sub3 = (a: Vec3, b: Vec3): Vec3 => [a[0] - b[0], a[1] - b[1], a[2] - b[2]]
const scale3 = (a: Vec3, s: number): Vec3 => [a[0] * s, a[1] * s, a[2] * s]
const dot3 = (a: Vec3, b: Vec3) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
const cross = (a: Vec3, b: Vec3): Vec3 => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
const len3 = (a: Vec3) => Math.hypot(a[0], a[1], a[2])

/**
 * The tangent frame simpleCreateTangents writes for one triangle, and the bitangent the hit
 * shader rebuilds from it. Null when the triangle or its UVs are degenerate.
 */
function tangentFrame(p: Vec3[], uv: ArrayLike<number>, i: number[]): { t: Vec3; b: Vec3 } | null {
  const e1 = sub3(p[1], p[0])
  const e2 = sub3(p[2], p[0])
  const nraw = cross(e1, e2)
  const nlen = len3(nraw)
  if (nlen < 1e-12) return null
  const n = scale3(nraw, 1 / nlen)
  const d1x = uv[i[1] * 2] - uv[i[0] * 2]
  const d1y = uv[i[1] * 2 + 1] - uv[i[0] * 2 + 1]
  const d2x = uv[i[2] * 2] - uv[i[0] * 2]
  const d2y = uv[i[2] * 2 + 1] - uv[i[0] * 2 + 1]
  const det = d1x * d2y - d2x * d1y
  if (Math.abs(det) < 1e-12) return null
  const f = 1 / det
  const tangent = scale3(sub3(scale3(e1, d2y), scale3(e2, d1y)), f)
  const bitangent = scale3(sub3(scale3(e1, d2x), scale3(e2, d1x)), f)
  const w = dot3(cross(tangent, bitangent), n) > 0 ? 1 : -1
  const ortho = sub3(tangent, scale3(n, dot3(n, tangent)))
  const ol = len3(ortho)
  if (ol < 1e-8) return null
  const t = scale3(ortho, 1 / ol)
  return { t, b: scale3(cross(n, t), w) }
}

/** θ whose shader direction (cos θ, -sin θ) lies along `edge` in the tangent frame. */
function rotationOf(edge: Vec3, frame: { t: Vec3; b: Vec3 }): number | null {
  const tx = dot3(edge, frame.t)
  const ty = dot3(edge, frame.b)
  if (Math.hypot(tx, ty) < 1e-8) return null
  return Math.atan2(-ty, tx)
}

/** Smaller angle between two undirected axes, in 0..π/2. */
function axisDelta(a: number, b: number): number {
  let d = Math.abs(a - b) % Math.PI
  if (d > Math.PI / 2) d = Math.PI - d
  return d
}

interface Vote {
  weight: number
  theta: number
}

/**
 * Each vertex's id among the distinct positions. Cards split per triangle, unindexed meshes and
 * UV seams repeat a position under several indices, and an edge between them is still shared.
 */
function weld(position: ArrayLike<number>): Uint32Array {
  const n = Math.floor(position.length / 3)
  let lo = Infinity
  let hi = -Infinity
  for (let i = 0; i < n * 3; i++) {
    lo = Math.min(lo, position[i])
    hi = Math.max(hi, position[i])
  }
  const q = Math.max(hi - lo, 1e-12) * WELD
  const ids = new Uint32Array(n)
  const seen = new Map<string, number>()
  for (let i = 0; i < n; i++) {
    const key = `${Math.round(position[i * 3] / q)},${Math.round(position[i * 3 + 1] / q)},${Math.round(position[i * 3 + 2] / q)}`
    let id = seen.get(key)
    if (id === undefined) {
      id = seen.size
      seen.set(key, id)
    }
    ids[i] = id
  }
  return ids
}

/** One vote per triangle: its longest unshared edge, when that edge is clearly the long one. */
function votesOf(part: StrandMesh): Vote[] {
  const index = part.index
  const vertexCount = Math.floor(part.position.length / 3)
  const count = index ? index.length : vertexCount
  const ranges = part.ranges?.length ? part.ranges : [{ start: 0, count }]
  const ids = weld(part.position)
  const tris: number[] = []
  for (const range of ranges) {
    const end = Math.min(range.start + range.count, count)
    for (let i = range.start; i + 2 < end; i += 3) {
      const i0 = index ? index[i] : i
      const i1 = index ? index[i + 1] : i + 1
      const i2 = index ? index[i + 2] : i + 2
      if (ids[i0] === ids[i1] || ids[i1] === ids[i2] || ids[i2] === ids[i0]) continue
      tris.push(i0, i1, i2)
    }
  }
  // edges by welded ends; a * vertexCount + b stays exact well past any mesh size
  const edgeKey = (a: number, b: number) => (ids[a] < ids[b] ? ids[a] * vertexCount + ids[b] : ids[b] * vertexCount + ids[a])
  const shared = new Map<number, number>()
  for (let k = 0; k < tris.length; k += 3) {
    for (let e = 0; e < 3; e++) {
      const key = edgeKey(tris[k + e], tris[k + ((e + 1) % 3)])
      shared.set(key, (shared.get(key) ?? 0) + 1)
    }
  }
  const pos = part.position
  const uv = part.uv
  const at = (i: number): Vec3 => [pos[i * 3], pos[i * 3 + 1], pos[i * 3 + 2]]
  const votes: Vote[] = []
  for (let k = 0; k < tris.length; k += 3) {
    const corner = [tris[k], tris[k + 1], tris[k + 2]]
    const p = corner.map(at)
    const frame = tangentFrame(p, uv, corner)
    if (!frame) continue
    // the candidates are the triangle's least-shared edges: once per card, or twice where a card is
    // doubled at the same place (both sides), while the diagonal and the steps of a strip count more
    const uses = [0, 1, 2].map((e) => shared.get(edgeKey(corner[e], corner[(e + 1) % 3])) ?? 0)
    const least = Math.min(...uses)
    let best: { len: number; edge: Vec3 } | null = null
    let second = 0
    for (let e = 0; e < 3; e++) {
      if (uses[e] !== least) continue
      const a = corner[e]
      const b = corner[(e + 1) % 3]
      const edge = sub3(p[(e + 1) % 3], p[e])
      const len = len3(edge)
      if (len <= 1e-8 || Math.hypot(uv[b * 2] - uv[a * 2], uv[b * 2 + 1] - uv[a * 2 + 1]) <= 1e-8) continue
      if (!best || len > best.len) {
        second = best?.len ?? 0
        best = { len, edge }
      } else if (len > second) second = len
    }
    if (!best || best.len < second * EDGE_RATIO) continue
    const theta = rotationOf(best.edge, frame)
    if (theta !== null) votes.push({ weight: best.len, theta })
  }
  return votes
}

function estimateFromVotes(votes: Vote[]): StrandEstimate | null {
  let c = 0
  let s = 0
  let weight = 0
  for (const vote of votes) {
    c += vote.weight * Math.cos(2 * vote.theta)
    s += vote.weight * Math.sin(2 * vote.theta)
    weight += vote.weight
  }
  if (weight <= 0) return null
  const rotation = 0.5 * Math.atan2(s, c)
  let agreed = 0
  for (const vote of votes) if (axisDelta(vote.theta, rotation) <= AGREE) agreed += vote.weight
  const confidence = agreed / weight
  if (confidence < STRAND_CONFIDENCE) return null
  return { rotation, confidence }
}

/**
 * The anisotropy rotation of these meshes, or null when their long edges do not agree. Several
 * meshes of one material are one estimate: the extension is per material.
 */
export function estimateStrandDirection(parts: StrandMesh[]): StrandEstimate | null {
  return estimateFromVotes(parts.flatMap(votesOf))
}

/**
 * The anisotropyStrength that roughens the main lobe across the strand as much as Iray does, or
 * null when the material asks for a round highlight.
 *
 * Iray (MDL base::anisotropy_conversion) keeps the roughness along its tangent and divides it by
 * (1 - anisotropy) on the other axis. The renderer takes the glTF roughness r to α = r² and raises
 * the anisotropy axis to lerp(α, 1, strength²). Iray stretches only its glossy layer, while the
 * dual lobes folded into the same glTF lobe stay round, so the stretch is weighted by the glossy
 * layer's share of that lobe (`glossyShare`). Glossy Anisotropy itself used as the strength is far
 * stronger: on Noki Veil Fringe (0.75, roughness 0.2) it made the across-strand α 0.58 instead of
 * about 0.09, and the hair went matte.
 */
export function strandStrength(s: Surface, roughness: number, glossyShare: number): number | null {
  const anisotropy = s.glossyAnisotropy ?? DEFAULT_GLOSSY_ANISOTROPY
  if (!(anisotropy > 0) || !(glossyShare > 0)) return null
  const alpha = roughness * roughness
  if (alpha >= 1) return null
  const stretch = 1 + glossyShare * (1 / Math.max(1 - anisotropy, 1e-4) - 1)
  const across = Math.min(1, alpha * stretch)
  const strength = Math.sqrt((across - alpha) / (1 - alpha))
  return strength > 1e-3 ? strength : null
}

type Attribute = THREE.BufferAttribute | THREE.InterleavedBufferAttribute

/** An attribute's components, packed: interleaved and normalized attributes go through their accessors. */
function packed(attr: Attribute, size: 2 | 3): ArrayLike<number> {
  const plain = attr as THREE.BufferAttribute
  if (!(attr as THREE.InterleavedBufferAttribute).isInterleavedBufferAttribute && plain.itemSize === size && !plain.normalized)
    return plain.array
  const out = new Float32Array(attr.count * size)
  for (let i = 0; i < attr.count; i++) {
    out[i * size] = attr.getX(i)
    out[i * size + 1] = attr.getY(i)
    if (size === 3) out[i * size + 2] = attr.getZ(i)
  }
  return out
}

const versionOf = (attr: Attribute) => ((attr as THREE.InterleavedBufferAttribute).isInterleavedBufferAttribute ? (attr as THREE.InterleavedBufferAttribute).data.version : (attr as THREE.BufferAttribute).version)

/**
 * The positions, UVs and index ranges of one material on a mesh. `materialIndex` null is the whole
 * geometry: GLTFExporter writes a mesh with one material as one primitive, groups or not. Null
 * without a UV set, or when no group uses the material.
 */
export function strandMeshOf(mesh: THREE.Mesh, materialIndex: number | null): StrandMesh | null {
  const geometry = mesh.geometry
  const position = geometry.attributes.position as Attribute | undefined
  const uv = geometry.attributes.uv as Attribute | undefined
  if (!position || !uv) return null
  const groups = materialIndex === null ? [] : geometry.groups.filter((g) => g.materialIndex === materialIndex)
  if (materialIndex !== null && !groups.length) return null
  return {
    position: packed(position, 3),
    uv: packed(uv, 2),
    index: geometry.index ? (geometry.index.array as ArrayLike<number>) : null,
    ranges: groups.length ? groups.map((g) => ({ start: g.start, count: g.count })) : null,
  }
}

/** Votes per geometry and material slot, kept while the positions, UVs and index are unchanged. */
const voteCache = new WeakMap<THREE.BufferGeometry, Map<number | null, { stamp: string; votes: Vote[] }>>()

function cachedVotes(mesh: THREE.Mesh, materialIndex: number | null): Vote[] {
  const g = mesh.geometry
  const position = g.attributes.position as Attribute | undefined
  const uv = g.attributes.uv as Attribute | undefined
  if (!position || !uv) return []
  const stamp = `${versionOf(position)},${versionOf(uv)},${g.index?.version ?? -1},${g.index?.count ?? -1}`
  let slots = voteCache.get(g)
  if (!slots) {
    slots = new Map()
    voteCache.set(g, slots)
  }
  const hit = slots.get(materialIndex)
  if (hit && hit.stamp === stamp) return hit.votes
  const part = strandMeshOf(mesh, materialIndex)
  const votes = part ? votesOf(part) : []
  slots.set(materialIndex, { stamp, votes })
  return votes
}

/** The anisotropy rotation for strands at `strand`: a quarter turn, across them. In -π/2..π/2. */
export function acrossStrand(strand: number): number {
  const r = strand + Math.PI / 2
  return r > Math.PI / 2 ? r - Math.PI : r
}

/**
 * The anisotropy rotation of each hair material, for toGltf. Kept per viewer material, not on the
 * parsed Surface: a Surface can stand behind several materials, and each is its own glTF material.
 */
const rotations = new WeakMap<THREE.Material, number>()

/** The rotation measured for this material at the last export, if its cards agreed. Across the strand. */
export function anisotropyRotationOf(m: THREE.Material): number | undefined {
  return rotations.get(m)
}

/** A material that takes `from`'s place on the same meshes (a preset) keeps its measured direction. */
export function inheritStrand(from: THREE.Material, to: THREE.Material) {
  const rotation = rotations.get(from)
  if (rotation === undefined) rotations.delete(to)
  else rotations.set(to, rotation)
}

/**
 * Measures each hair material on these meshes. A material whose cards disagree is left without a
 * direction, and so is one that had a direction and no longer agrees. One material on several
 * meshes is one glTF material, so those meshes vote together. The direction is measured whatever
 * the strength: toGltf reads Glossy Anisotropy, and a live edit or preset can change it.
 */
export function assignHairStrands(meshes: THREE.Mesh[]) {
  const users = new Map<THREE.Material, { mesh: THREE.Mesh; index: number | null }[]>()
  for (const mesh of meshes) {
    if (mesh.userData.outlineHull) continue
    const multi = Array.isArray(mesh.material)
    const mats = multi ? (mesh.material as THREE.Material[]) : [mesh.material as THREE.Material]
    mats.forEach((mat, i) => {
      if (!mat || surfaceOf(mat)?.kind !== 'hair') return
      const entry = { mesh, index: multi ? i : null }
      const list = users.get(mat)
      if (list) list.push(entry)
      else users.set(mat, [entry])
    })
  }
  for (const [mat, entries] of users) {
    const estimate = estimateFromVotes(entries.flatMap((e) => cachedVotes(e.mesh, e.index)))
    if (estimate) rotations.set(mat, acrossStrand(estimate.rotation))
    else rotations.delete(mat)
  }
}
