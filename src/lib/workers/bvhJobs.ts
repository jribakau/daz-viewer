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

const mul4 = (a: ArrayLike<number>, b: ArrayLike<number>, out: Float32Array | Float64Array, at = 0) => {
  for (let c = 0; c < 4; c++)
    for (let r = 0; r < 4; r++) out[at + c * 4 + r] = a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1] + a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3]
}

/** Positions, normals and tangents in world space at the pose. */
function bake(b: BakeInput): { position: Float32Array; normal: Float32Array | null; tangent: Float32Array | null } {
  const count = b.position.length / 3
  const pos = new Float32Array(count * 3)
  const nrm = b.normal ? new Float32Array(count * 3) : null
  const tan = b.tangent ? new Float32Array(count * 4) : null
  const W = b.world, N = b.normalMatrix
  // per bone: bindMatrixInverse * (bone world * bone inverse) * bindMatrix, so a vertex only sums
  const nb = b.boneMatrices ? b.boneMatrices.length / 16 : 0
  const bones = new Float64Array(nb * 16)
  if (b.boneMatrices && b.bindMatrix && b.bindMatrixInverse) {
    const tmp = new Float64Array(16)
    for (let i = 0; i < nb; i++) {
      mul4(b.boneMatrices.subarray(i * 16, i * 16 + 16), b.bindMatrix, tmp)
      mul4(b.bindMatrixInverse, tmp, bones, i * 16)
    }
  }
  const M = new Float64Array(16)
  const morphs = b.morphPositions.map((p, k) => ({ p, n: b.morphNormals[k], w: b.influences[k] ?? 0 })).filter((m) => m.w)
  for (let i = 0; i < count; i++) {
    let x = b.position[i * 3], y = b.position[i * 3 + 1], z = b.position[i * 3 + 2]
    let nx = 0, ny = 0, nz = 0
    if (b.normal) (nx = b.normal[i * 3]), (ny = b.normal[i * 3 + 1]), (nz = b.normal[i * 3 + 2])
    for (const m of morphs) {
      const dx = m.p[i * 3], dy = m.p[i * 3 + 1], dz = m.p[i * 3 + 2]
      if (b.relative) (x += dx * m.w), (y += dy * m.w), (z += dz * m.w)
      else (x += (dx - x) * m.w), (y += (dy - y) * m.w), (z += (dz - z) * m.w)
      if (b.normal && m.n) {
        const ax = m.n[i * 3], ay = m.n[i * 3 + 1], az = m.n[i * 3 + 2]
        if (b.relative) (nx += ax * m.w), (ny += ay * m.w), (nz += az * m.w)
        else (nx += (ax - nx) * m.w), (ny += (ay - ny) * m.w), (nz += (az - nz) * m.w)
      }
    }
    let tx = 0, ty = 0, tz = 0
    if (b.tangent) (tx = b.tangent[i * 4]), (ty = b.tangent[i * 4 + 1]), (tz = b.tangent[i * 4 + 2])
    if (nb && b.skinIndex && b.skinWeight) {
      M.fill(0)
      for (let j = 0; j < 4; j++) {
        const w = b.skinWeight[i * 4 + j]
        if (!w) continue
        const bi = b.skinIndex[i * 4 + j]
        if (bi >= nb) continue
        for (let e = 0; e < 16; e++) M[e] += bones[bi * 16 + e] * w
      }
      // applyMatrix4, with its divide by w
      const vw = 1 / (M[3] * x + M[7] * y + M[11] * z + M[15] || 1)
      const sx = (M[0] * x + M[4] * y + M[8] * z + M[12]) * vw
      const sy = (M[1] * x + M[5] * y + M[9] * z + M[13]) * vw
      const sz = (M[2] * x + M[6] * y + M[10] * z + M[14]) * vw
      x = sx
      y = sy
      z = sz
      // transformDirection: the upper 3 x 3, normalised
      const dir = (ax: number, ay: number, az: number): [number, number, number] => {
        const rx = M[0] * ax + M[4] * ay + M[8] * az, ry = M[1] * ax + M[5] * ay + M[9] * az, rz = M[2] * ax + M[6] * ay + M[10] * az
        const l = Math.hypot(rx, ry, rz) || 1
        return [rx / l, ry / l, rz / l]
      }
      if (b.normal) [nx, ny, nz] = dir(nx, ny, nz)
      if (b.tangent) [tx, ty, tz] = dir(tx, ty, tz)
    }
    const ww = 1 / (W[3] * x + W[7] * y + W[11] * z + W[15] || 1)
    pos[i * 3] = (W[0] * x + W[4] * y + W[8] * z + W[12]) * ww
    pos[i * 3 + 1] = (W[1] * x + W[5] * y + W[9] * z + W[13]) * ww
    pos[i * 3 + 2] = (W[2] * x + W[6] * y + W[10] * z + W[14]) * ww
    if (nrm) {
      const rx = N[0] * nx + N[3] * ny + N[6] * nz, ry = N[1] * nx + N[4] * ny + N[7] * nz, rz = N[2] * nx + N[5] * ny + N[8] * nz
      const l = Math.hypot(rx, ry, rz) || 1
      nrm[i * 3] = rx / l
      nrm[i * 3 + 1] = ry / l
      nrm[i * 3 + 2] = rz / l
    }
    if (tan) {
      const rx = W[0] * tx + W[4] * ty + W[8] * tz, ry = W[1] * tx + W[5] * ty + W[9] * tz, rz = W[2] * tx + W[6] * ty + W[10] * tz
      const l = Math.hypot(rx, ry, rz) || 1
      tan[i * 4] = rx / l
      tan[i * 4 + 1] = ry / l
      tan[i * 4 + 2] = rz / l
      tan[i * 4 + 3] = b.tangent![i * 4 + 3]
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
  const bvh = build({ position: baked.position.slice(), index, groups: args.groups })
  return { ...baked, bvh }
}

export const bvhJobs = { build, bake, bakeAndBuild }
export type BvhJobs = typeof bvhJobs
