// Builds the path tracer's BVHs in a pool of workers, so a scene of several large meshes builds in
// parallel and the page keeps drawing meanwhile.

import * as THREE from 'three/webgpu'
import { MeshBVH } from 'three-mesh-bvh'
import { WorkerPool, poolSize } from './rpc'
import type { BakeInput, BvhJobs } from './bvhJobs'

const pool = new WorkerPool<BvhJobs>(
  poolSize(),
  () => new Worker(new URL('./bvh.worker.ts', import.meta.url), { type: 'module' }),
  async () => (await import('./bvhJobs')).bvhJobs,
)

type WithBvh = THREE.BufferGeometry & { boundsTree?: unknown }

/**
 * Gives every geometry without one a BVH, built in the pool, and tangents when it has normals and
 * UVs but no tangents (the tracer would otherwise make them on this thread). The build reorders
 * the index, so a geometry's index takes the reordered one. Resolves once all are attached.
 */
export async function buildBvhs(geometries: Iterable<THREE.BufferGeometry>): Promise<void> {
  const todo = [...new Set(geometries)].filter((g) => !(g as WithBvh).boundsTree && g.attributes.position)
  await Promise.all(
    todo.map(async (g) => {
      const pos = g.attributes.position as THREE.BufferAttribute
      // positions as plain floats, copied: the page keeps drawing from its own
      const position = pos.array instanceof Float32Array && pos.itemSize === 3 && !(pos as unknown as THREE.InterleavedBufferAttribute).isInterleavedBufferAttribute ? pos.array.slice() : packed(pos)
      const index = g.index ? (g.index.array as Uint32Array | Uint16Array).slice() : null
      const wantTangents = !g.attributes.tangent && g.attributes.normal && g.attributes.uv
      const normal = wantTangents ? floats(g.attributes.normal as Attr) : null
      const uv = wantTangents ? floats(g.attributes.uv as Attr) : null
      const groups = g.groups.map((x) => ({ start: x.start, count: x.count, materialIndex: x.materialIndex }))
      const moved = [position, index, normal, uv].filter((a) => a !== null).map((a) => a.buffer as ArrayBuffer)
      // least busy: a static build keeps nothing on the worker
      const out = await pool.call('buildWithTangents', { position, index, groups, normal, uv }, moved)
      // the geometry may have been re-indexed meanwhile (polygons hidden): its old BVH would not fit
      if (g.index && g.index.count !== out.index.length) return
      if (out.tangent && !g.attributes.tangent) g.setAttribute('tangent', new THREE.BufferAttribute(out.tangent, 4))
      ;(g as WithBvh).boundsTree = MeshBVH.deserialize(out as never, g as never, { setIndex: true })
    }),
  )
}

function packed(attr: THREE.BufferAttribute): Float32Array {
  const out = new Float32Array(attr.count * 3)
  for (let i = 0; i < attr.count; i++) {
    out[i * 3] = attr.getX(i)
    out[i * 3 + 1] = attr.getY(i)
    out[i * 3 + 2] = attr.getZ(i)
  }
  return out
}

type Attr = THREE.BufferAttribute | THREE.InterleavedBufferAttribute

/** An attribute's values as a plain Float32Array of its own (de-interleaved, de-quantised). */
function floats(a: Attr): Float32Array {
  const plain = a as THREE.BufferAttribute
  if (!(a as THREE.InterleavedBufferAttribute).isInterleavedBufferAttribute && plain.array instanceof Float32Array && !plain.normalized) return plain.array.slice()
  const n = a.itemSize
  const out = new Float32Array(a.count * n)
  for (let i = 0; i < a.count; i++) for (let c = 0; c < n; c++) out[i * n + c] = a.getComponent(i, c)
  return out
}

/** Copied as they are: what the tracer reads besides positions, normals and tangents. */
const COPY_ATTRIBUTES = ['uv', 'uv1', 'uv2', 'color']

const _bone = new THREE.Matrix4()

/** An attribute's values as plain floats: its own array when it already is one and `copy` is off. */
function floatsOf(a: Attr, copy: boolean): Float32Array {
  const plain = a as THREE.BufferAttribute
  if (!copy && !(a as THREE.InterleavedBufferAttribute).isInterleavedBufferAttribute && plain.array instanceof Float32Array && !plain.normalized) return plain.array
  return floats(a)
}

/**
 * What bake() needs to pose `mesh` as it is now. `copy` makes every array the input's own (for a
 * worker to take); without it plain float attributes are read in place. `shading` adds normals and
 * tangents, which picking doesn't need.
 */
export function bakeInput(mesh: THREE.Mesh, opts: { copy: boolean; shading: boolean }): BakeInput {
  const src = mesh.geometry
  const skinned = (mesh as THREE.SkinnedMesh).isSkinnedMesh ? (mesh as THREE.SkinnedMesh) : null
  const attr = (name: string) => src.attributes[name] as Attr | undefined
  const get = (a: Attr | undefined) => (a ? floatsOf(a, opts.copy) : null)
  let boneMatrices: Float32Array | null = null
  if (skinned) {
    const { bones, boneInverses } = skinned.skeleton
    boneMatrices = new Float32Array(bones.length * 16)
    bones.forEach((b, i) => _bone.multiplyMatrices(b.matrixWorld, boneInverses[i]).toArray(boneMatrices!, i * 16))
  }
  const morphs = (src.morphAttributes.position ?? []) as Attr[]
  return {
    position: get(attr('position'))!,
    normal: opts.shading ? get(attr('normal')) : null,
    tangent: opts.shading ? get(attr('tangent')) : null,
    morphPositions: morphs.map((a) => get(a)!),
    morphNormals: morphs.map((_, k) => (opts.shading && src.morphAttributes.normal?.[k] ? get(src.morphAttributes.normal[k] as Attr) : null)),
    influences: [...(mesh.morphTargetInfluences ?? [])],
    relative: src.morphTargetsRelative,
    skinIndex: skinned ? get(attr('skinIndex')) : null,
    skinWeight: skinned ? get(attr('skinWeight')) : null,
    boneMatrices,
    bindMatrix: skinned ? new Float32Array(skinned.bindMatrix.elements) : null,
    bindMatrixInverse: skinned ? new Float32Array(skinned.bindMatrixInverse.elements) : null,
    world: new Float32Array(mesh.matrixWorld.elements),
    normalMatrix: new Float32Array(new THREE.Matrix3().getNormalMatrix(mesh.matrixWorld).elements),
  }
}

/**
 * A skinned and/or morphed mesh baked into static world-space geometry at its current pose, with
 * its BVH: the pose is read here and now, the arithmetic and the BVH build run in a worker.
 * Written out rather than using three-mesh-bvh's StaticGeometryGenerator, which calls
 * skeleton.computeBoneTexture(): that reallocates boneMatrices at a padded size and breaks
 * WebGPURenderer's previous-frame bone buffers (TRAA velocity), throwing every raster frame.
 */
export async function bakeMesh(mesh: THREE.Mesh): Promise<THREE.BufferGeometry> {
  const src = mesh.geometry
  const attr = (name: string) => src.attributes[name] as Attr | undefined
  const input = bakeInput(mesh, { copy: true, shading: true })
  const index = src.index ? (src.index.array as Uint32Array | Uint16Array).slice() : null
  // for tangents, when the mesh has none: made from the baked normals, in the worker
  const uv = !input.tangent && input.normal && attr('uv') ? floats(attr('uv')!) : null
  const groups = src.groups.map((g) => ({ start: g.start, count: g.count, materialIndex: g.materialIndex }))
  // a mirrored world transform flips winding; keep faces pointing the same way
  const flip = mesh.matrixWorld.determinant() < 0
  // the copies made above move to the worker. The pose tree stays in the worker that built it;
  // the same mesh has to land there again or the next bake builds a second tree.
  const out = await pool.call('bakeAndBuild', { ...input, index, groups, flip, uv }, transferList(input, index, uv), mesh.uuid)

  const geometry = new THREE.BufferGeometry()
  geometry.setAttribute('position', new THREE.BufferAttribute(out.position, 3))
  if (out.normal) geometry.setAttribute('normal', new THREE.BufferAttribute(out.normal, 3))
  if (out.tangent) geometry.setAttribute('tangent', new THREE.BufferAttribute(out.tangent, 4))
  for (const name of COPY_ATTRIBUTES) {
    const a = attr(name)
    if (a) geometry.setAttribute(name, new THREE.BufferAttribute(floats(a), a.itemSize))
  }
  geometry.setIndex(new THREE.BufferAttribute(out.bvh.index, 1))
  for (const g of groups) geometry.addGroup(g.start, g.count, g.materialIndex)
  ;(geometry as WithBvh).boundsTree = MeshBVH.deserialize(out.bvh as never, geometry as never, { setIndex: true })
  return geometry
}

const versionOf = (a: Attr | undefined) =>
  !a ? -1 : (a as THREE.InterleavedBufferAttribute).isInterleavedBufferAttribute ? (a as THREE.InterleavedBufferAttribute).data.version : (a as THREE.BufferAttribute).version

/**
 * A static mesh's geometry as the tracer gets it: the live attributes, shared, on a geometry of
 * its own with its own index. The BVH build reorders that index and the tracer's tangents are
 * added to it, so neither lands on the geometry the page draws (where tangents would change how
 * the real-time view shades normal maps after a first capture, and go stale under CPU morphs).
 * Kept, with its BVH and tangents, while positions, normals and index stay the same: CPU morphs
 * bump the first two, hidden polygons replace the index. Here rather than in userData, which
 * exporters serialize.
 */
const staticProxies = new WeakMap<THREE.BufferGeometry, { geometry: THREE.BufferGeometry; position: number; normal: number; index: THREE.BufferAttribute | null }>()

export function staticGeometry(src: THREE.BufferGeometry): THREE.BufferGeometry {
  const position = versionOf(src.attributes.position), normal = versionOf(src.attributes.normal)
  const kept = staticProxies.get(src)
  if (kept && kept.position === position && kept.normal === normal && kept.index === src.index) return kept.geometry
  const geometry = new THREE.BufferGeometry()
  for (const [name, a] of Object.entries(src.attributes)) geometry.setAttribute(name, a)
  if (src.index) geometry.setIndex(new THREE.BufferAttribute((src.index.array as Uint32Array | Uint16Array).slice(), 1))
  for (const g of src.groups) geometry.addGroup(g.start, g.count, g.materialIndex)
  geometry.setDrawRange(src.drawRange.start, src.drawRange.count)
  geometry.name = src.name
  staticProxies.set(src, { geometry, position, normal, index: src.index })
  return geometry
}

/**
 * Everything bakeMesh() reads besides the geometry's identity, as numbers to compare: a bake whose
 * key, geometry and index are unchanged would come out the same. That is the mesh's place, its
 * attributes' and index's versions (CPU morphs and hidden polygons bump them), GPU morph weights,
 * and for a skinned mesh its bind matrix and every bone's pose and inverse.
 */
export function bakeKey(mesh: THREE.Mesh): Float64Array {
  const g = mesh.geometry
  const out: number[] = [...mesh.matrixWorld.elements]
  for (const name of Object.keys(g.attributes).sort()) out.push(versionOf(g.attributes[name] as Attr))
  out.push(g.index?.version ?? -1, g.groups.length)
  for (const w of mesh.morphTargetInfluences ?? []) out.push(w)
  const sk = mesh as THREE.SkinnedMesh
  if (sk.isSkinnedMesh && sk.skeleton) {
    out.push(...sk.bindMatrix.elements)
    sk.skeleton.bones.forEach((b, i) => out.push(...b.matrixWorld.elements, ...sk.skeleton.boneInverses[i].elements))
  }
  return Float64Array.from(out)
}

export function sameKey(a: Float64Array, b: Float64Array): boolean {
  if (a.length !== b.length) return false
  for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) return false
  return true
}

function transferList(input: BakeInput, index: Uint32Array | Uint16Array | null, uv: Float32Array | null): Transferable[] {
  const list = new Set<ArrayBuffer>()
  const add = (a: ArrayBufferView | null) => {
    if (a && a.buffer instanceof ArrayBuffer) list.add(a.buffer)
  }
  for (const a of [input.position, input.normal, input.tangent, input.skinIndex, input.skinWeight, input.boneMatrices, index, uv, ...input.morphPositions, ...input.morphNormals]) add(a)
  return [...list]
}
