// Format dispatch plus the post-load pipeline every model goes through: PBR conversion,
// DAZ presets, colour spaces, shadows, unit scale, texture downsizing and morph discovery.

import * as THREE from 'three/webgpu'
import type { AssetSource } from '../ipc'
import { extOf } from '../ipc'
import { createLoadContext, disposeObject, downsizeTextures, type LoadContext } from '../viewer/Textures'
import { convertMaterials, fixColorSpaces } from '../materials/convert'
import { applyDazPresets, looksLikeDazFigure } from '../materials/daz'
import type { PoseRig } from '../pose/PoseRig'
import type { LoadTimer } from '../perf'
import type { DsonAttach, DsonResult } from './dson/figure'
import type { DsonStore } from './dson/parse'
import { applyEmission, type SceneLighting } from './dson/emission'
import type { Wardrobe } from '../wardrobe/Wardrobe'
import { MorphSet } from '../morphs/MorphSet'
import { loadGltf } from './gltf'
import { loadFbx } from './fbx'
import { loadObj } from './obj'

export const MODEL_EXTENSIONS = ['glb', 'gltf', 'fbx', 'obj', 'duf', 'dsf']

export interface LoadRequest {
  source: AssetSource
  /** Path of the model file relative to `source`. */
  rel: string
  /** Searched by file name for textures that aren't where the model says. */
  fallbacks: AssetSource[]
  maxTextureSize: number
  /** Native DAZ loader only: base URL of the BC7 texture cache server, used when the library is a folder. */
  textureCache?: string
  renderer: THREE.WebGPURenderer
  /** Native DAZ loader only: the content library the .duf's asset URIs resolve against. */
  library?: AssetSource | null
  /**
   * Native DAZ loader only: the one store of this operation. A file read to decide what a .duf is
   * (a wearable? a preset?) answers the loader that then builds it, instead of being parsed again.
   */
  store?: DsonStore
  onProgress?: (message: string) => void
  /** Records how long each stage of the load takes. */
  timer?: LoadTimer
  /** Native DAZ loader only: how many times to subdivide SubD geometry (figures, most clothing); 0 draws the cage. */
  subdivision?: number
  /** Native DAZ loader only: build the file as a wearable for this already loaded figure. */
  attach?: DsonAttach
  /**
   * Aborted when the load is no longer wanted (another model replaces it, loadQueue.ts). The
   * loaders stop at their next checkpoint, free what they built and throw the abort.
   */
  signal?: AbortSignal
}

export interface RawLoad {
  root: THREE.Object3D
  animations: THREE.AnimationClip[]
  /** Morph targets the loader created itself (DSON); otherwise discovered from the meshes. */
  morphs?: MorphSet
  /** The format already applied DAZ-specific materials (DSON). */
  materialsFinal?: boolean
  unitsCm?: boolean
  /** Posing for a DAZ figure (DSON). */
  rig?: PoseRig
  /** DSON: the figure and the items worn on it. */
  dson?: DsonResult
  /** DSON: the camera exposure and environment the scene sets. */
  lighting?: SceneLighting | null
}

export type ModelStats = { meshes: number; triangles: number; materials: number; textures: number; bones: number }

/** Where a model was opened from, so a scene file can open it again. */
export interface ModelSource {
  /** Absolute path on disk; null for an item opened from the content library by `rel`. */
  path: string | null
  /** Path relative to its mounted folder or content library. */
  rel: string
  /** The content library a .duf resolves against, when it was inferred from the path. */
  libraryRoot: string | null
}

export interface LoadedModel {
  root: THREE.Object3D
  animations: THREE.AnimationClip[]
  morphs: MorphSet
  /** Set by the app's open actions (Tauri); absent for browser drops, which have no path. */
  source?: ModelSource
  /** Present for DAZ figures loaded natively: bone channels, limits, presets, joint correctives. */
  rig?: PoseRig
  name: string
  format: string
  warnings: string[]
  /**
   * Resolves once the textures have arrived, with the warnings only they can raise (missing
   * files, downsized images). A DAZ figure is returned, and shown, before its textures load:
   * until then each map draws as a neutral placeholder.
   */
  textures: Promise<string[]>
  isDazFigure: boolean
  stats: ModelStats
  dson?: DsonResult
  /** DAZ figures loaded natively: what they wear, and putting clothing, hair and anatomy on. */
  wardrobe?: Wardrobe
  /** DSON: the camera exposure and environment the scene sets. */
  lighting?: SceneLighting | null
}

/** Counts meshes, triangles, materials, textures and bones under `root`. */
export function modelStats(root: THREE.Object3D): ModelStats {
  let meshes = 0
  let triangles = 0
  let bones = 0
  const materials = new Set<THREE.Material>()
  root.traverse((o) => {
    const mesh = o as THREE.Mesh
    if ((o as THREE.Bone).isBone) bones++
    if (!mesh.isMesh) return
    meshes++
    const g = mesh.geometry
    triangles += (g.index ? g.index.count : g.attributes.position.count) / 3
    ;(Array.isArray(mesh.material) ? mesh.material : [mesh.material]).forEach((m) => m && materials.add(m))
  })
  const textures = new Set<THREE.Texture>()
  materials.forEach((m) => {
    for (const v of Object.values(m)) if (v && (v as THREE.Texture).isTexture) textures.add(v)
  })
  return { meshes, triangles: Math.round(triangles), materials: materials.size, textures: textures.size, bones }
}

/**
 * Fraction of triangles whose winding disagrees with their stored vertex normals. Inverted
 * hulls (toon outline shells) flip the winding while keeping outward normals, so they score ~1.
 */
function invertedFraction(geo: THREE.BufferGeometry): number {
  const pos = geo.attributes.position
  const nrm = geo.attributes.normal
  if (!pos || !nrm) return 0
  const idx = geo.index
  const n = idx ? idx.count : pos.count
  const a = new THREE.Vector3()
  const b = new THREE.Vector3()
  const c = new THREE.Vector3()
  const vn = new THREE.Vector3()
  const t = new THREE.Vector3()
  const step = Math.max(1, Math.floor(n / 3 / 2000)) * 3 // sample up to ~2000 triangles
  let flipped = 0
  let total = 0
  for (let i = 0; i + 2 < n; i += step) {
    const i0 = idx ? idx.getX(i) : i
    const i1 = idx ? idx.getX(i + 1) : i + 1
    const i2 = idx ? idx.getX(i + 2) : i + 2
    a.fromBufferAttribute(pos, i0)
    b.fromBufferAttribute(pos, i1).sub(a)
    c.fromBufferAttribute(pos, i2).sub(a)
    const face = b.cross(c)
    if (face.lengthSq() === 0) continue
    vn.fromBufferAttribute(nrm, i0).add(t.fromBufferAttribute(nrm, i1)).add(t.fromBufferAttribute(nrm, i2))
    total++
    if (face.dot(vn) < 0) flipped++
  }
  return total ? flipped / total : 0
}

/**
 * Toon "inverted hull" outlines are a second, slightly larger copy of the model with flipped
 * faces. Rasterisation culls them from outside; the path tracer treats one-sided surfaces as
 * blocking light from both sides, so the shell would black out everything inside it.
 */
function markOutlineHulls(root: THREE.Object3D): number {
  let count = 0
  // copies of a prop share their geometry: sample it once
  const inverted = new Map<THREE.BufferGeometry, number>()
  const invertedOf = (g: THREE.BufferGeometry) => {
    let f = inverted.get(g)
    if (f === undefined) inverted.set(g, (f = invertedFraction(g)))
    return f
  }
  root.traverse((o) => {
    const mesh = o as THREE.Mesh
    if (!mesh.isMesh) return
    const mats = Array.isArray(mesh.material) ? mesh.material : [mesh.material]
    const named = /outline|inverted.?hull|ink.?line/i.test(`${mesh.name} ${mats.map((m) => m?.name).join(' ')}`)
    const oneSided = mats.every((m) => m && m.side !== THREE.DoubleSide)
    if (!oneSided) return
    const backSide = mats.every((m) => m.side === THREE.BackSide)
    if (named || backSide || invertedOf(mesh.geometry) > 0.9) {
      mesh.userData.noTrace = true
      mesh.userData.outlineHull = true
      count++
    }
  })
  return count
}

export function dirOf(rel: string): string {
  const norm = rel.replace(/\\/g, '/')
  const i = norm.lastIndexOf('/')
  return i < 0 ? '' : norm.slice(0, i)
}

export function baseUrlFor(source: AssetSource, rel: string): string {
  const d = dirOf(rel)
  const u = source.url(d)
  return u.endsWith('/') ? u : `${u}/`
}

export async function loadModel(req: LoadRequest): Promise<LoadedModel> {
  const ext = extOf(req.rel)
  const name = req.rel.split('/').pop() ?? req.rel
  const progress = req.onProgress ?? (() => {})
  const timer = req.timer
  const ctx: LoadContext = createLoadContext(
    req.source,
    req.fallbacks,
    (done, total) => progress(`Loading files ${done}/${total}`),
    req.maxTextureSize,
  )

  req.signal?.throwIfAborted()
  progress(`Reading ${name}`)
  let raw: RawLoad
  switch (ext) {
    case 'glb':
    case 'gltf':
      raw = await loadGltf(req, ctx)
      break
    case 'fbx':
      raw = await loadFbx(req, ctx)
      break
    case 'obj':
      raw = await loadObj(req, ctx)
      break
    case 'duf':
    case 'dsf': {
      const { loadDson } = await import('./dson/figure')
      raw = await loadDson(req, ctx)
      break
    }
    default:
      throw new Error(`Unsupported file type: .${ext}`)
  }
  const dson = ext === 'duf' || ext === 'dsf'
  // wanted no longer: free what the file built (textures in flight stay with their manager)
  if (req.signal?.aborted) {
    disposeObject(raw.root)
    req.signal.throwIfAborted()
  }
  // the DSON loader marks its own stages
  if (!dson) timer?.mark('parse')
  // A DAZ figure goes on screen without waiting for its textures: they come from the texture
  // cache (or are cooked into it on first use, which can take seconds a map) and fill in place,
  // with placeholders meanwhile. Other formats wait: their textures are downsized below, and a
  // glTF's embedded images arrive with the file anyway.
  if (!dson) {
    await ctx.settled()
    if (req.signal?.aborted) {
      disposeObject(raw.root)
      req.signal.throwIfAborted()
    }
    timer?.mark('textures')
  }

  const root = raw.root
  root.name ||= name
  progress('Preparing materials')
  convertMaterials(root)
  const isDazFigure = raw.materialsFinal ? true : looksLikeDazFigure(root)
  if (isDazFigure && !raw.materialsFinal) applyDazPresets(root)
  fixColorSpaces(root)
  timer?.mark('materials')

  root.traverse((o) => {
    const mesh = o as THREE.Mesh
    if (!mesh.isMesh) return
    mesh.castShadow = true
    mesh.receiveShadow = true
    if ((mesh as THREE.SkinnedMesh).isSkinnedMesh) mesh.frustumCulled = false
  })

  // DAZ and many FBX exports are in centimetres; a 170-unit figure should be 1.7 m.
  root.updateMatrixWorld(true)
  // the rest-pose size from the geometries' own boxes: Box3.setFromObject would skin every vertex
  // of a skinned mesh on the CPU, which for a subdivided figure takes a few hundred milliseconds
  const box = new THREE.Box3()
  const part = new THREE.Box3()
  root.traverse((o) => {
    const mesh = o as THREE.Mesh
    if (!mesh.isMesh || !mesh.geometry?.attributes.position) return
    if (!mesh.geometry.boundingBox) mesh.geometry.computeBoundingBox()
    box.union(part.copy(mesh.geometry.boundingBox!).applyMatrix4(mesh.matrixWorld))
  })
  const height = box.getSize(new THREE.Vector3()).length()
  if (raw.unitsCm || ((ext === 'fbx' || ext === 'obj') && height > 60)) {
    root.scale.multiplyScalar(0.01)
    root.updateMatrixWorld(true)
  }
  timer?.mark('bounds')

  // Iray emitters: physical brightness from luminance and the scene's exposure, for the path tracers.
  // Worn items aren't scaled to metres here; they take their figure's scale when put on.
  if (dson) applyEmission(root, raw.lighting ?? null, raw.unitsCm ? 1 : 0.01)

  // warnings so far; missing files and downsized images come with the textures
  const warnings = [...ctx.warnings]
  const hulls = markOutlineHulls(root)
  if (hulls) warnings.push(`${hulls} outline shell mesh(es) are shown in real-time only; the path tracer skips them`)
  const finishTextures = async () => {
    const resized = await downsizeTextures(root, req.maxTextureSize)
    const late = ctx.warnings.filter((w) => !warnings.includes(w))
    if (resized) late.push(`${resized} texture(s) downsized to ${req.maxTextureSize}px`)
    return late
  }
  let textures: Promise<string[]>
  if (dson) {
    textures = ctx.settled().then(finishTextures)
  } else {
    progress('Optimising textures')
    const late = await finishTextures()
    warnings.push(...late)
    textures = Promise.resolve([])
    timer?.mark('downsize textures')
  }

  progress('Collecting morphs')
  const morphs = raw.morphs ?? MorphSet.fromObject(root, raw.animations)
  timer?.mark('collect morphs')

  return {
    root,
    animations: raw.animations,
    morphs,
    rig: raw.rig,
    name,
    format: ext,
    warnings,
    textures,
    isDazFigure,
    stats: modelStats(root),
    dson: raw.dson,
    lighting: raw.lighting,
  }
}
