// Bounding volume hierarchies for the path tracer, built off the page's thread: the same
// three-mesh-bvh build the tracer would run itself (SAH, leaves of five triangles), serialized
// for the page to attach to its geometry.

import { BufferAttribute, BufferGeometry } from 'three'
import { MeshBVH, SAH } from 'three-mesh-bvh'

export interface BvhInput {
  position: Float32Array
  index: Uint32Array | Uint16Array | null
  groups: { start: number; count: number; materialIndex?: number }[]
}

export interface BvhOutput {
  roots: ArrayBuffer[]
  /** The index, reordered by the build: the geometry must take it with the BVH. */
  index: Uint32Array | Uint16Array
  indirectBuffer: Uint32Array | Uint16Array | null
  version: number
}

/** The tracer's BVH options (WebGPUPathTracer.setScene). */
export const BVH_OPTIONS = { strategy: SAH, targetLeafSize: 5 }

function build({ position, index, groups }: BvhInput): BvhOutput {
  const geometry = new BufferGeometry()
  geometry.setAttribute('position', new BufferAttribute(position, 3))
  if (index) geometry.setIndex(new BufferAttribute(index, 1))
  for (const g of groups) geometry.addGroup(g.start, g.count, g.materialIndex)
  const bvh = new MeshBVH(geometry, BVH_OPTIONS)
  const s = MeshBVH.serialize(bvh, { cloneBuffers: false }) as unknown as BvhOutput
  return { roots: s.roots, index: s.index, indirectBuffer: s.indirectBuffer ?? null, version: s.version }
}

/**
 * A skinned and/or morphed mesh at its current pose, for baking into static world-space geometry:
 * the same arithmetic three applies on the GPU, done once here. Matrices are column-major, as
 * three stores them.
 */
export interface BakeInput {
  position: Float32Array
  normal: Float32Array | null
  /** xyzw per vertex. */
  tangent: Float32Array | null
  /** Morph targets (three's morphAttributes) and their influences. */
  morphPositions: Float32Array[]
  morphNormals: (Float32Array | null)[]
  influences: number[]
  relative: boolean
  /** Skinning: four bones and weights per vertex, and per bone its world matrix times its inverse bind matrix. */
  skinIndex: Uint16Array | Uint8Array | Uint32Array | Float32Array | null
  skinWeight: Float32Array | null
  boneMatrices: Float32Array | null
  bindMatrix: Float32Array | null
  bindMatrixInverse: Float32Array | null
  world: Float32Array
  /** Upper 3 x 3 of the world matrix's inverse transpose. */
  normalMatrix: Float32Array
}

const mul4 = (a: ArrayLike<number>, b: ArrayLike<number>, out: Float64Array) => {
  for (let c = 0; c < 4; c++)
    for (let r = 0; r < 4; r++) out[c * 4 + r] = a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1] + a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3]
}

/** Floats per transform: a 3 x 4 for positions, then 3 x 3s for normals and tangents (column-major). */
const STRIDE = 30
const NRM = 12
const TAN = 21

/**
 * The vertex transforms, one per bone, with the world matrix's linear part folded in: what a vertex
 * blends by its weights (its translation is added after, unweighted, as three's shader does). An
 * unskinned mesh has one, the world matrix, at weight 1.
 */
function transforms(b: BakeInput, skinned: boolean): Float64Array {
  const W = b.world
  const N = b.normalMatrix
  // per bone: bindMatrixInverse * (bone world * bone inverse) * bindMatrix
  const nb = skinned ? b.boneMatrices!.length / 16 : 1
  const out = new Float64Array(nb * STRIDE)
  const S = new Float64Array(16)
  const tmp = new Float64Array(16)
  S[0] = S[5] = S[10] = S[15] = 1
  for (let k = 0; k < nb; k++) {
    if (skinned) {
      mul4(b.boneMatrices!.subarray(k * 16, k * 16 + 16), b.bindMatrix!, tmp)
      mul4(b.bindMatrixInverse!, tmp, S)
    }
    const o = k * STRIDE
    for (let c = 0; c < 4; c++)
      for (let r = 0; r < 3; r++) {
        // positions: world's 3 x 3 times S, all four columns
        out[o + c * 3 + r] = W[r] * S[c * 4] + W[4 + r] * S[c * 4 + 1] + W[8 + r] * S[c * 4 + 2]
        if (c === 3) continue
        // normals: the normal matrix times S's 3 x 3; tangents: world's 3 x 3 times it
        out[o + NRM + c * 3 + r] = N[r] * S[c * 4] + N[3 + r] * S[c * 4 + 1] + N[6 + r] * S[c * 4 + 2]
        out[o + TAN + c * 3 + r] = out[o + c * 3 + r]
      }
  }
  return out
}

/**
 * `base` with the morphs added, as three's shader adds them: relative targets are offsets; absolute
 * ones are shapes, blended from the base by their influences.
 */
function morphed(base: Float32Array, targets: (Float32Array | null)[], influences: number[], relative: boolean): Float32Array {
  const out = base.slice()
  targets.forEach((t, k) => {
    const w = influences[k] ?? 0
    if (!t || !w) return
    if (relative) for (let j = 0; j < out.length; j++) out[j] += t[j] * w
    else for (let j = 0; j < out.length; j++) out[j] += (t[j] - base[j]) * w
  })
  return out
}

/** Positions, normals and tangents in world space at the pose. */
function bake(b: BakeInput): { position: Float32Array; normal: Float32Array | null; tangent: Float32Array | null } {
  const count = b.position.length / 3
  const pos = morphed(b.position, b.morphPositions, b.influences, b.relative)
  const nrm = b.normal ? morphed(b.normal, b.morphNormals, b.influences, b.relative) : null
  const tan = b.tangent ? new Float32Array(count * 4) : null
  const src = b.tangent
  const skinned = !!(b.boneMatrices && b.bindMatrix && b.bindMatrixInverse && b.skinIndex && b.skinWeight)
  const xf = transforms(b, skinned)
  const nb = xf.length / STRIDE
  const skinIndex = skinned ? b.skinIndex : null
  const skinWeight = b.skinWeight
  const tx = b.world[12], ty = b.world[13], tz = b.world[14]
  // a vertex on several bones blends their transforms here; one on a single bone at full weight reads it directly
  const blend = new Float64Array(STRIDE)
  const used = tan ? STRIDE : nrm ? TAN : NRM
  for (let i = 0; i < count; i++) {
    let m = xf
    let o = 0
    if (skinIndex && skinWeight) {
      let n = 0
      let only = -1
      for (let j = 0; j < 4; j++) {
        const w = skinWeight[i * 4 + j]
        const k = skinIndex[i * 4 + j]
        if (w && k < nb) {
          n++
          only = w === 1 ? k : -1
        }
      }
      if (n === 1 && only >= 0) o = only * STRIDE
      else {
        blend.fill(0, 0, used)
        for (let j = 0; j < 4; j++) {
          const w = skinWeight[i * 4 + j]
          const k = skinIndex[i * 4 + j]
          if (!w || k >= nb) continue
          for (let e = 0, f = k * STRIDE; e < used; e++, f++) blend[e] += xf[f] * w
        }
        m = blend
      }
    }
    const i3 = i * 3
    const x = pos[i3], y = pos[i3 + 1], z = pos[i3 + 2]
    pos[i3] = m[o] * x + m[o + 3] * y + m[o + 6] * z + m[o + 9] + tx
    pos[i3 + 1] = m[o + 1] * x + m[o + 4] * y + m[o + 7] * z + m[o + 10] + ty
    pos[i3 + 2] = m[o + 2] * x + m[o + 5] * y + m[o + 8] * z + m[o + 11] + tz
    if (nrm) {
      const a = nrm[i3], c = nrm[i3 + 1], d = nrm[i3 + 2], q = o + NRM
      const rx = m[q] * a + m[q + 3] * c + m[q + 6] * d
      const ry = m[q + 1] * a + m[q + 4] * c + m[q + 7] * d
      const rz = m[q + 2] * a + m[q + 5] * c + m[q + 8] * d
      const l = 1 / (Math.sqrt(rx * rx + ry * ry + rz * rz) || 1)
      nrm[i3] = rx * l
      nrm[i3 + 1] = ry * l
      nrm[i3 + 2] = rz * l
    }
    if (tan && src) {
      const i4 = i * 4
      const a = src[i4], c = src[i4 + 1], d = src[i4 + 2], q = o + TAN
      const rx = m[q] * a + m[q + 3] * c + m[q + 6] * d
      const ry = m[q + 1] * a + m[q + 4] * c + m[q + 7] * d
      const rz = m[q + 2] * a + m[q + 5] * c + m[q + 8] * d
      const l = 1 / (Math.sqrt(rx * rx + ry * ry + rz * rz) || 1)
      tan[i4] = rx * l
      tan[i4 + 1] = ry * l
      tan[i4 + 2] = rz * l
      tan[i4 + 3] = src[i4 + 3]
    }
  }
  return { position: pos, normal: nrm, tangent: tan }
}

/**
 * Bakes a mesh at its pose and builds its BVH, in one job. `flip` reverses the winding (a mirrored
 * world transform); `index` and `groups` are the mesh's.
 */
function bakeAndBuild(args: BakeInput & { index: Uint32Array | Uint16Array | null; groups: BvhInput['groups']; flip: boolean }) {
  const baked = bake(args)
  let index = args.index
  if (index && args.flip) {
    for (let i = 0; i + 2 < index.length; i += 3) {
      const t = index[i + 1]
      index[i + 1] = index[i + 2]
      index[i + 2] = t
    }
  }
  if (!index) index = null
  // the build reads the positions and reorders only the index: it can have the baked array itself
  const bvh = build({ position: baked.position, index, groups: args.groups })
  return { ...baked, bvh }
}

export const bvhJobs = { build, bake, bakeAndBuild }
export type BvhJobs = typeof bvhJobs
