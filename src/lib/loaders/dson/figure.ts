// Native DAZ loader. Reads a .duf scene/character file (or a bare .dsf asset) from the content
// library and builds three.js meshes with UVs, smooth seam-free normals, skeleton and skin
// weights, Iray Uber materials, and morphs (applied scene values eagerly, the rest lazily).
//
// Posing: the main figure gets a PoseRig (bone channels with limits, pose presets, joint
// correctives); conforming clothing bones follow it by name, or by a cross-generation alias
// when the outfit was built for a different Genesis figure. Its dials and pose run through its
// ERC formulas (pose/FigureDriver), which drive morphs, bones and joint centres.
//
// Worn items: clothing, hair and anatomy conform to the main figure, fitted to its morphs by
// projection (follow.ts). With `req.attach` the file is a wearable put on a figure that is already
// loaded: its "@selection" nodes become items for that figure instead of a scene of their own.
//
// SubD geometry is subdivided `req.subdivision` times (DAZ renders figures at level 2); morphs,
// skin weights and fitting work on the cage and are refined with it (geometry.ts).

import * as THREE from 'three/webgpu'
import type { LoadRequest, RawLoad } from '../index'
import type { LoadContext } from '../../viewer/Textures'
import type { AssetSource } from '../../ipc'
import { FolderSource } from '../../ipc'
import { listFiles } from './listing'
import { disposeObject, loadCachedTexture, notifyTextureChanged, releasePlaceholder, setPlaceholder } from '../../viewer/Textures'
import { initialTextureSize, trackTexture } from '../../viewer/TextureStreamer'
import { sceneLighting } from './emission'
import { MorphSet, type MorphFollower } from '../../morphs/MorphSet'
import { DsonStore, MissingFileError, parseRef, channelValue, vec3Channel, type Json } from './parse'
import { baseProductFor, isBaseFigureFile, productsFor } from './products'
import { describePreset, PresetFileError } from './presets'
import { buildGeometry, copyDsonMesh, parseUvSet, ribbonWidths, setHiddenPolygons, widenRibbons, type DsonMesh, type UvSet } from './geometry'
import { hasRows } from './rows'
import { norm } from '../../materials/parse/dson'
import { buildRig, applySkin, type Rig, type JointData } from './skin'
import { collectChannels, collectImages, buildMaterial, materialKey, type Channel, type TextureGetter } from './materials'
import { morphsFromDoc, loadMorphFile, drivenMorphs, groupFromPath, HIDDEN_MORPH, type FigureMesh } from './morphs'
import { followerFor, parseGraft, parseRigidity, type Graft, type Rigidity } from './follow'
import { buildDforce, simulationKind } from './dforce'
import { matchBone } from '../../wardrobe/fit/bones'
import { conformTargetOf } from '../../wardrobe/fit/generation'
import { footChannels, type FootChannel } from '../../wardrobe/fit/heel'
import { PoseRig, threeOrder } from '../../pose/PoseRig'
import { FigureDriver } from '../../pose/FigureDriver'
import { LoadTimer } from '../../perf'

const SKIP_NODE_TYPES = new Set(['bone', 'camera', 'light'])

const DEG = THREE.MathUtils.DEG2RAD

/** The loaded figure items are fitted to: what a later wearable load needs to know about it. */
export interface DsonFigure {
  library: AssetSource
  /** The figure's scene node group; conforming items go under it, beside the skeleton. */
  group: THREE.Object3D
  rig: Rig
  /** The body mesh items are fitted to. */
  body: FigureMesh
}

/** A worn item: one wearable's nodes, which go on and come off together. */
export interface DsonItem {
  key: string
  label: string
  /** Top-level objects, each with the figure bone it hangs from ('' for the figure itself). */
  objects: { object: THREE.Object3D; bone: string }[]
  /** DSON names of its nodes, which hierarchical presets address. */
  nodeNames: Set<string>
  /** "file#id" of the node definitions it was built from: the same item worn twice shares them. */
  sources: Set<string>
  /** Skeletons that follow the figure's pose. */
  rigs: Rig[]
  meshes: THREE.Mesh[]
  /** Fit to the figure's morphs; registered once the item's morphs are merged into the figure's. */
  followers: MorphFollower[]
  /** Body polygons a geograft replaces. */
  hiddenPolys: number[] | null
  /** Channels only this item has (fit adjustments, styles), removed with it. */
  channels: string[]
  /** Morph id (lowercase) -> channel name, for presets that set the item's morphs. */
  morphIds: Map<string, string>
  /** Asset URL of the figure this wearable was authored for, when the file names one. */
  conformTarget: string | null
  /** Foot and toe rotations the wearable asks the figure to adopt (a heel). */
  footPose: FootChannel[]
}

export interface DsonResult {
  figure: DsonFigure | null
  items: DsonItem[]
}

/** Puts a wearable on an already loaded figure (see DsonItem). */
export interface DsonAttach {
  figure: DsonFigure
  /** The figure's morphs: which channels exist decides what the item's own morphs are for. */
  morphs: MorphSet
  /** Unique per wear, so two items' adjustment channels never share a name. */
  key: string
}

/** True for a .duf meant to be put on the selected figure (clothing, hair, anatomy, hand props). */
export function isWearable(doc: Json): boolean {
  if (doc?.asset_info?.type === 'wearable') return true
  return ((doc?.scene?.nodes ?? []) as Json[]).some((n) => String(n.parent ?? '').startsWith('name://@selection') && (n.geometries ?? []).length)
}

/** Loads library textures for DSON materials, one texture per path and colour space. */
export function textureGetter(library: AssetSource, ctx: LoadContext, opts: { textureCache?: string; maxTextureSize: number; signal?: AbortSignal }): TextureGetter {
  const texLoader = new THREE.TextureLoader(ctx.manager)
  const texCache = new Map<string, THREE.Texture>()
  const cacheBase = opts.textureCache
  const cacheSource = cacheBase && library instanceof FolderSource ? library : null
  const normRel = (path: string) => {
    let rel = path
    try {
      rel = decodeURIComponent(path)
    } catch {
      /* already decoded */
    }
    return rel.replace(/\\/g, '/').replace(/^\/+/, '')
  }
  return (path, srgb, o) => {
    const rel = normRel(path)
    const blend = o?.blend
    const normal = !!o?.normal
    // a blend is the cooker's work: without it there is none
    if (blend && !cacheSource) return null
    const over = blend ? { ...blend, path: blend.path ? normRel(blend.path) : null } : undefined
    const key = `${rel.toLowerCase()}|${srgb}${normal ? '|n' : ''}${over ? `|${over.path?.toLowerCase() ?? '-'}|${over.tint.map((v) => v.toFixed(4)).join(',')}|${over.weight.toFixed(4)}` : ''}`
    let t = texCache.get(key)
    if (!t) {
      const url = library.url(rel)
      // the manager supplies decoders for formats browsers can't read, like TIFF
      type ImageLoader = { load(url: string, onLoad?: (t: THREE.Texture) => void): THREE.Texture }
      const loader = (ctx.manager.getHandler(url) as unknown as ImageLoader | null) ?? texLoader
      // the figure shows before its textures arrive (loadModel doesn't wait for them), so each
      // starts as a placeholder that the image replaces in place
      t = new THREE.Texture()
      setPlaceholder(t, o?.cutout ? 'cutout' : normal ? 'normal' : srgb ? 'color' : 'data')
      // the source image, decoded to an ImageBitmap by the manager's loaders
      const loadSource = (into: THREE.Texture) =>
        loader.load(url, (src) => {
          releasePlaceholder(into)
          into.image = src.image
          into.needsUpdate = true
          // the cache path announces through the streamer; a source image only lands here
          notifyTextureChanged()
        })
      if (cacheSource) {
        const at = (maxSize: number) => cacheSource.cachedUrl(cacheBase!, rel, { srgb, flipY: true, maxSize, blend: over, normal })
        const tex = t
        loadCachedTexture(ctx.manager, t, at(initialTextureSize(opts.maxTextureSize)), { url, flipY: true }, loadSource, (full) => {
          // a load that was cancelled leaves its textures to be collected, not tracked for good
          if (!opts.signal?.aborted) trackTexture(tex, at, full, opts.maxTextureSize)
        })
      } else loadSource(t)
      t.name = rel.split('/').pop() ?? rel
      t.colorSpace = srgb ? THREE.SRGBColorSpace : THREE.NoColorSpace
      // Genesis UVs use one 0..1 tile per surface group (UDIM-style); repeat maps each tile home
      t.wrapS = t.wrapT = THREE.RepeatWrapping
      t.anisotropy = 8
      texCache.set(key, t)
    }
    return t
  }
}

/**
 * A DSON node's transform: rotation and scale about its centre point, in its orientation frame,
 * then translation. Geometry is stored in rest-pose world space, so this is relative to the parent.
 */
function nodeTransform(group: THREE.Object3D, node: Json, def: Json) {
  const t = vec3Channel(node.translation ?? def.translation)
  const r = vec3Channel(node.rotation ?? def.rotation)
  const s = vec3Channel(node.scale ?? def.scale, [1, 1, 1])
  const gs = channelValue(node.general_scale ?? def.general_scale, 1)
  const c = vec3Channel(node.center_point ?? def.center_point)
  const o = vec3Channel(node.orientation ?? def.orientation)
  const order = String(def.rotation_order ?? node.rotation_order ?? 'XYZ')
  const orientOrder = (/^[XYZ]{3}$/.test(order) ? order : 'XYZ') as THREE.EulerOrder
  const orient = new THREE.Quaternion().setFromEuler(new THREE.Euler(o[0] * DEG, o[1] * DEG, o[2] * DEG, orientOrder))
  const rot = new THREE.Quaternion().setFromEuler(new THREE.Euler(r[0] * DEG, r[1] * DEG, r[2] * DEG, threeOrder(order)))
  const q = orient.clone().multiply(rot).multiply(orient.clone().invert())
  group.quaternion.copy(q)
  group.scale.set(s[0] * gs, s[1] * gs, s[2] * gs)
  const center = new THREE.Vector3(c[0], c[1], c[2])
  group.position.set(t[0], t[1], t[2]).add(center).sub(center.clone().multiply(group.scale).applyQuaternion(q))
}

/**
 * Whether a node is a DAZ Studio instance: a drawn copy of another node (Create › New Node
 * Instance), or an instance group of many (UltraScatter and similar). They carry no geometry of
 * their own, only an "Instance Target" channel, and instance groups an `instance_items` list. The
 * names follow the Diffeomorphic Blender importer; no sample file has been checked here.
 */
function isDazInstance(node: Json | undefined): boolean {
  return ((node?.extra ?? []) as Json[]).some(
    (e) => /(^|\/)instance(_group)?$/.test(String(e?.type ?? '')) || 'instance_items' in (e ?? {}) || ((e?.channels ?? []) as Json[]).some((c) => (c?.channel ?? c)?.id === 'Instance Target'),
  )
}

/** A group under `bone` that cancels its rest offset, so nodes in figure space can hang from it. */
export function boneMount(bone: THREE.Bone): THREE.Group {
  const g = new THREE.Group()
  g.name = `${bone.name} attachment`
  const c = (bone.userData.dson as JointData | undefined)?.center
  // bones sit at their joint centre with no rest rotation, so the offset is a translation
  if (c) g.position.set(-c[0], -c[1], -c[2])
  bone.add(g)
  return g
}

/** A bone of `rig` by id or name. */
export function findBone(rig: Rig, name: string): THREE.Bone | undefined {
  return rig.bones.get(name) ?? [...rig.bones.values()].find((b) => b.name === name)
}

export async function loadDson(req: LoadRequest, ctx: LoadContext): Promise<RawLoad> {
  const library = req.library ?? req.source
  const file = req.rel.replace(/^\/+/, '')
  const timer = req.timer ?? new LoadTimer(file)
  const store = req.store ?? new DsonStore(library, timer)
  const doc = await store.load(file)
  req.signal?.throwIfAborted()
  timer.mark('read file')
  // camera, pose, material and render-settings presets: let the app apply or explain them
  const preset = describePreset(doc)
  if (preset) throw new PresetFileError(file, preset, doc)
  const warn = (msg: string) => ctx.warnings.push(msg)
  const progress = req.onProgress ?? (() => {})
  const attach = req.attach ?? null

  // ---- textures, shared across every surface
  const tex = textureGetter(library, ctx, req)

  const images = new Map<string, string>()
  collectImages(doc, images)

  const root = new THREE.Group()
  /** A checkpoint: when the load is no longer wanted, frees what it has built so far and stops. */
  const checkpoint = () => {
    if (!req.signal?.aborted) return
    disposeObject(root)
    req.signal.throwIfAborted()
  }
  root.name = (doc.asset_info?.id as string | undefined)?.split('/').pop()?.replace(/%20/g, ' ') ?? file.split('/').pop() ?? 'DAZ'
  const meshes: FigureMesh[] = []
  const instanceGroups = new Map<string, THREE.Object3D>()
  const skinned: { mesh: THREE.SkinnedMesh; bones: THREE.Bone[] }[] = []
  const figureFiles: string[] = []
  const rigs: Rig[] = []

  // ---- scene nodes (or a synthetic one for a bare .dsf)
  let nodes = (doc.scene?.nodes ?? []) as Json[]
  if (!nodes.length) {
    const figure = (doc.node_library ?? []).find((n: Json) => n.type === 'figure') ?? (doc.node_library ?? [])[0]
    const geos = (doc.geometry_library ?? []) as Json[]
    if (!geos.length) throw new Error('This file has no scene and no geometry. Open a character or figure .duf instead.')
    nodes = [{ id: figure?.id ?? 'node', url: figure ? `#${figure.id}` : '', label: figure?.label, geometries: geos.map((g) => ({ id: g.id, url: `#${g.id}` })) }]
  }
  const sceneMaterials = (doc.scene?.materials ?? []) as Json[]
  // scene materials by the geometry instance (or library geometry) they apply to, in file order
  const sceneMaterialsById = new Map<string | undefined, Json[]>()
  const sceneMaterialOrder = new Map<Json, number>()
  sceneMaterials.forEach((m, i) => {
    const id = parseRef(m.geometry ?? '', file)?.id
    const list = sceneMaterialsById.get(id)
    if (list) list.push(m)
    else sceneMaterialsById.set(id, [m])
    sceneMaterialOrder.set(m, i)
  })
  const sceneMaterialsFor = (instanceId: string, geometryId: string): Json[] => {
    const a = sceneMaterialsById.get(instanceId) ?? []
    const b = instanceId === geometryId ? [] : (sceneMaterialsById.get(geometryId) ?? [])
    if (!b.length) return a
    if (!a.length) return b
    return [...a, ...b].sort((x, y) => sceneMaterialOrder.get(x)! - sceneMaterialOrder.get(y)!)
  }

  // Morph dials the scene sets, and the node or geometry instance each one sits on: a character's
  // shape dials sit on the figure, a prop's on that one copy of it ("OL Box D-4").
  const applied = ((doc.scene?.modifiers ?? []) as Json[]).filter((m) => channelValue(m.channel, 0) !== 0 && typeof m.url === 'string')
  const morphOwners = new Set(applied.map((m) => parseRef(m.parent ?? '', file)?.id).filter(Boolean))

  // A prop placed many times is built once: geometry by library geometry and UV set, materials by
  // their resolved channels. Morphed copies get their own vertex buffers, since CPU morphs rewrite
  // them in place; figures (skinned, posed) are built from scratch.
  const geometryCache = new Map<string, Promise<DsonMesh>>()
  const materialCache = new Map<string, THREE.Material>()
  let built = 0

  // A character's scene file records each bone's final joint centre (after its shape morphs moved
  // it) in `preview`. Collected per figure scene node, so posing pivots where the body is.
  const previewCenters = new Map<string, Map<string, [number, number, number]>>()
  {
    const byId = new Map<string, Json>()
    for (const sn of nodes) byId.set(sn.id, sn)
    const parentOf = (sn: Json) => (typeof sn.parent === 'string' ? byId.get(decodeURIComponent(sn.parent.split('#').pop() ?? '')) : undefined)
    for (const sn of nodes) {
      const c = sn.preview?.center_point
      if (sn.preview?.type !== 'bone' || !Array.isArray(c) || c.length !== 3) continue
      let fig = parentOf(sn)
      for (let i = 0; i < 64 && fig?.preview?.type === 'bone'; i++) fig = parentOf(fig)
      const boneId = parseRef(sn.url ?? '', file)?.id
      if (!fig || !boneId) continue
      const map = previewCenters.get(fig.id) ?? new Map()
      map.set(boneId, [c[0], c[1], c[2]])
      previewCenters.set(fig.id, map)
    }
  }

  // Nodes are built in order (parents first), but the library files they reference can all be
  // fetched and parsed up front: a character pulls in the figure, clothing and hair files,
  // and fetching them one at a time leaves the disk idle while each one parses.
  {
    const refs = new Set<string>()
    const add = (uri: unknown, from: string) => {
      const ref = typeof uri === 'string' ? parseRef(uri, from) : null
      if (ref && ref.file !== file) refs.add(ref.file)
    }
    // only files the build always reads: a prefetched file that turns out to be missing is
    // reported, so optional ones (material and UV-set overrides) are left to load on demand
    for (const node of nodes) {
      add(node.url, file)
      for (const g of (node.geometries ?? []) as Json[]) add(g.url, file)
    }
    for (const f of refs) store.load(f).catch(() => {})
  }

  // Node definitions resolve concurrently (their files are prefetched above); groups and rigs
  // are then made in file order, parents before children.
  /** DAZ's node Visible switch, off in the scene file: a hidden helper such as a strand hair's growth cap. */
  const hiddenNode = (node: Json): boolean => {
    for (const e of (node?.extra ?? []) as Json[])
      for (const c of (e?.channels ?? []) as Json[]) {
        const ch = c?.channel ?? c
        if (ch?.id === 'Visible') return (ch.current_value ?? ch.value) === false
      }
    return false
  }
  /** Why nodes were skipped, for the error when none could be built. */
  const skipped: string[] = []
  const skip = (node: Json, e: unknown) => {
    console.warn(e)
    // missing files are reported once, together, after every node has been tried
    if (e instanceof MissingFileError) return
    const reason = `${node.label ?? node.id}: ${(e as Error)?.message ?? String(e)}`
    skipped.push(reason)
    warn(`Skipped ${reason}`)
  }
  const defs = await Promise.all(
    nodes.map(async (node) => {
      const nodeRef = parseRef(node.url ?? '', file)
      try {
        return { resolved: nodeRef?.id ? await store.resolve(nodeRef, 'node_library') : null }
      } catch (e) {
        return { error: e }
      }
    }),
  )
  interface MeshJob {
    node: Json
    group: THREE.Group
    type: string
    rig: Rig | null
    /** Where the meshes go among the group's children: after its rig, before child nodes. */
    at: number
    item: DsonItem | null
    /** The library file the node is defined in; its Morphs folder holds an item's own morphs. */
    defFile: string | null
  }
  const jobs: MeshJob[] = []

  // Worn items. Attaching, every "@selection" node starts one; in a scene, every node hung on the
  // main figure or one of its bones does. Child nodes belong to their parent's item.
  const items: DsonItem[] = []
  /** Scene node or geometry instance id -> its item. */
  const itemOf = new Map<string, DsonItem>()
  /** Scene bone node -> its figure's scene node and bone id, for props hung on a bone. */
  const boneNodes = new Map<string, { figure: string; bone: string }>()
  const rigOf = new Map<string, Rig>()
  let mainNode: string | null = null
  const newItem = (node: Json): DsonItem => {
    const key = attach ? `${attach.key}${items.length ? `.${items.length}` : ''}` : node.id
    const item: DsonItem = {
      key,
      label: node.label ?? node.name ?? node.id,
      objects: [],
      nodeNames: new Set(),
      sources: new Set(),
      rigs: [],
      meshes: [],
      followers: [],
      hiddenPolys: null,
      channels: [],
      morphIds: new Map(),
      conformTarget: null,
      footPose: [],
    }
    items.push(item)
    return item
  }

  /** Scene nodes that are DAZ Studio instances (drawn copies of another node), which aren't loaded. */
  const dazInstances: string[] = []
  nodes.forEach((node, i) => {
    const d = defs[i]
    if ('error' in d) return skip(node, d.error)
    const { resolved } = d
    const def = resolved?.entry ?? {}
    const type = def.type ?? node.type
    const parentRef = typeof node.parent === 'string' ? node.parent : ''
    const parentId = parentRef ? decodeURIComponent(parentRef.split('#').pop() ?? '') : ''
    if (type === 'bone') {
      const figure = rigOf.has(parentId) ? parentId : boneNodes.get(parentId)?.figure
      const boneId = parseRef(node.url ?? '', file)?.id
      if (figure && boneId) boneNodes.set(node.id, { figure, bone: boneId })
      const item = itemOf.get(parentId)
      if (item) itemOf.set(node.id, item)
    }
    if (SKIP_NODE_TYPES.has(type)) return

    const group = new THREE.Group()
    group.name = node.label ?? def.label ?? node.name ?? node.id
    group.userData.dsonNode = node.name ?? node.id
    nodeTransform(group, node, def)

    // where it hangs, and the worn item it is part of
    let item = itemOf.get(parentId) ?? null
    const selection = /^name:\/\/@selection(?:\/([^:]*))?:?$/.exec(parentRef)
    const onBone = boneNodes.get(parentId)
    const parentBone = onBone ? rigOf.get(onBone.figure)?.bones.get(onBone.bone) : undefined
    if (attach && !item) {
      // put on the figure later, by the wardrobe
      root.add(group)
      item = newItem(node)
      item.objects.push({ object: group, bone: selection?.[1] ? decodeURIComponent(selection[1]) : '' })
    } else if (parentBone) {
      const mount = boneMount(parentBone)
      mount.add(group)
      if (!item && onBone!.figure === mainNode) {
        item = newItem(node)
        item.objects.push({ object: mount, bone: onBone!.bone })
      }
    } else {
      ;(instanceGroups.get(parentId) ?? root).add(group)
      if (!item && mainNode && parentId === mainNode) {
        item = newItem(node)
        item.objects.push({ object: group, bone: '' })
      }
    }
    if (item) {
      item.nodeNames.add(node.name ?? node.id)
      if (resolved && (node.geometries ?? []).length) item.sources.add(`${resolved.file}#${def.id}`.toLowerCase())
      itemOf.set(node.id, item)
      for (const g of (node.geometries ?? []) as Json[]) if (g?.id) itemOf.set(g.id, item)
    }
    instanceGroups.set(node.id, group)
    if (!(node.geometries ?? []).length) {
      if (isDazInstance(node) || isDazInstance(def)) dazInstances.push(group.name)
      return
    }

    let rig: Rig | null = null
    if (resolved && type === 'figure') {
      const main = mainNode ? rigOf.get(mainNode) : attach?.figure.rig
      // an item binds at the figure's joint centres, which a character's shape has moved
      const centers = item && main ? fitCenters(resolved.doc.node_library ?? [], previewCenters.get(node.id), main, !!attach) : previewCenters.get(node.id)
      rig = buildRig(resolved.doc.node_library ?? [], centers)
      if (rig) {
        group.add(rig.root)
        rigs.push(rig)
        rigOf.set(node.id, rig)
        if (item) item.rigs.push(rig)
        else if (!attach) mainNode ??= node.id
      }
      figureFiles.push(resolved.file)
    }
    jobs.push({ node, group, type, rig, at: group.children.length, item, defFile: resolved?.file ?? null })
  })
  if (dazInstances.length) {
    const names = dazInstances.slice(0, 3).join(', ') + (dazInstances.length > 3 ? ` and ${dazInstances.length - 3} more` : '')
    warn(`DAZ Studio instances aren't drawn yet, so these are missing: ${names}`)
  }

  // Meshes for every node at once, so UV-set and material files load while others build. They
  // are added in file order afterwards, which keeps the scene tree and morph targeting stable.
  /** Conforming item meshes, fitted to the body once the figure's morphs are known. */
  const itemParts: { item: DsonItem; fm: FigureMesh; conforms: boolean; graft: Graft | null; rigidity: Rigidity | null; defFile: string | null }[] = []
  let done = 0
  const results = await Promise.all(
    jobs.map(async (job) => {
      try {
        return await buildMeshes(job)
      } catch (e) {
        skip(job.node, e)
        return []
      } finally {
        progress(`Building ${job.node.label ?? job.node.id} (${++done}/${jobs.length})`)
      }
    }),
  )
  jobs.forEach(({ group, at, item, rig, defFile }, i) => {
    const out = results[i]
    if (!out.length) return
    group.add(...out.map((r) => r.mesh))
    group.children.splice(at, 0, ...group.children.splice(group.children.length - out.length))
    for (const r of out) {
      built++
      if (r.bones) skinned.push({ mesh: r.mesh as THREE.SkinnedMesh, bones: r.bones })
      if (r.figureMesh) meshes.push(r.figureMesh)
      if (!item) continue
      item.meshes.push(r.mesh)
      // skinned to a skeleton of its own: it conforms, so it follows the body's shape too
      if (r.figureMesh) itemParts.push({ item, fm: r.figureMesh, conforms: !!(rig && r.bones), graft: r.graft, rigidity: r.rigidity, defFile })
      if (r.figureMesh && !r.figureMesh.dson.fullIndex.length) warn(`${group.name} has no polygons or strands, so it isn't drawn`)
    }
  })
  checkpoint()
  timer.mark('build nodes')

  async function buildMeshes({ node, type, rig, item }: MeshJob) {
    const out: { mesh: THREE.Mesh; bones: THREE.Bone[] | null; figureMesh: FigureMesh | null; graft: Graft | null; rigidity: Rigidity | null }[] = []
    for (const g of (node.geometries ?? []) as Json[]) {
      const gref = parseRef(g.url, file)
      if (!gref) continue
      const gres = await store.resolve(gref, 'geometry_library')
      if (!gres) {
        warn(`Missing geometry ${g.url}`)
        continue
      }
      const geo = gres.entry
      collectImages(gres.doc, images)

      // scene materials that apply to this geometry instance
      const mine = sceneMaterialsFor(g.id, geo.id)

      // UV set: a scene material may switch it (character presets do), otherwise the default
      const uvUri: string | undefined = mine.find((m) => typeof m.uv_set === 'string')?.uv_set ?? geo.default_uv_set
      const geometryKey = `${gres.file}#${geo.id}`
      const cacheable = type !== 'figure'
      // a dynamic surface is never the shared cache entry: the drape writes its own cage
      const simKind = simulationKind(doc, gres.doc, node.id, String(g.id ?? ''))
      const dynamic = simKind === 'dynamic' || simKind === 'addon'
      // strand ribbons are widened per instance, from that instance's materials
      const strands = !hasRows(geo.polylist?.values) && hasRows(geo.polyline_list?.values)
      const shared = cacheable && !dynamic && !strands && !morphOwners.has(node.id) && !morphOwners.has(g.id)
      const cacheKey = `${geometryKey}|${uvUri ?? ''}`
      // DSON marks SubD meshes; others (strand hair cards, props modelled as polygons) stay as they are
      const level = geo.type === 'subdivision_surface' ? Math.max(0, Math.min(3, req.subdivision ?? 0)) : 0
      const pending = cacheable ? geometryCache.get(cacheKey) : undefined
      let dm: DsonMesh
      if (pending) {
        const cached = await pending
        dm = shared ? cached : timer.time('geometry', () => copyDsonMesh(cached))
      } else {
        const build = (async () => {
          let uvSet: UvSet | null = null
          if (uvUri) {
            const uref = parseRef(uvUri, gres.file)
            const ures = uref ? await store.resolve(uref, 'uv_set_library').catch(() => null) : null
            if (ures) uvSet = parseUvSet(ures.entry)
            else warn(`Missing UV set ${uvUri}`)
          }
          return timer.timeAsync(level ? 'subdivision' : 'geometry', () => buildGeometry(geo, uvSet, level))
        })()
        // the cached one stays pristine: a morphed copy built first would hand on its edits
        if (cacheable) {
          const kept = shared ? build : build.then((m) => timer.time('geometry', () => copyDsonMesh(m)))
          kept.catch(() => {}) // a failed build is reported by this node; copies waiting on it report their own
          geometryCache.set(cacheKey, kept)
        }
        dm = await build
      }
      // copyDsonMesh aliases basePositions with the cache. A dynamic instance keeps its own.
      if (dynamic) dm.basePositions = dm.basePositions.slice()

      // materials, one per polygon material group
      const libMaterials = (gres.doc.material_library ?? []) as Json[]
      const materials = await Promise.all(
        dm.materialGroups.map(async (name) => {
          const lib = libMaterials.find((m) => (m.groups ?? []).includes(name)) ?? libMaterials.find((m) => m.id === name || m.name === name)
          // the geometry's own material, then each scene material for this group over the
          // library material it points at, merged in that order below
          const layers: [Json, string][] = [[lib, gres.file]]
          for (const sm of mine) {
            if (!(sm.groups ?? []).includes(name)) continue
            const ref = parseRef(sm.url ?? '', file)
            if (ref && ref.file !== gres.file) {
              const r2 = await store.resolve(ref, 'material_library').catch(() => null)
              if (r2) {
                collectImages(r2.doc, images)
                layers.push([r2.entry, r2.file])
              }
            }
            layers.push([sm, file])
          }
          return timer.time('materials', () => {
            const ch = new Map<string, Channel>()
            for (const [def, from] of layers) collectChannels(def, ch, images, from)
            const key = materialKey(name, ch)
            let m = materialCache.get(key)
            if (!m) {
              m = buildMaterial(name, ch, tex)
              // what a material preset starts from
              m.userData.dsonChannels = ch
              materialCache.set(key, m)
            }
            return m
          })
        }),
      )
      if (dm.ribbon) {
        const spacing = dm.ribbon.spacing
        widenRibbons(
          dm,
          materials.map((m) => {
            const ch = m.userData.dsonChannels as Map<string, Channel> | undefined
            const width = (name: string) => {
              const v = ch?.get(norm(name))?.value
              return typeof v === 'number' ? v : null
            }
            return ribbonWidths(width('Line Start Width'), width('Line End Width'), spacing)
          }),
        )
      }

      // skin binding lives in the geometry's file, keyed to the geometry id
      const skinMod = rig
        ? ((gres.doc.modifier_library ?? []) as Json[]).find((m) => {
            if (!m.skin) return false
            const ref = parseRef(m.skin.geometry ?? '', gres.file)
            return !ref?.id || ref.id === geo.id
          })
        : undefined
      const bones = rig && skinMod ? await timer.timeAsync('skin', () => applySkin(dm, skinMod.skin, rig)) : null

      const mesh = bones ? new THREE.SkinnedMesh(dm.geometry, materials) : new THREE.Mesh(dm.geometry, materials)
      mesh.name = geo.label ?? geo.name ?? g.id
      // the node's own mesh only: its children (a strand hair conforming to a hidden growth cap) stay
      if (hiddenNode(node)) mesh.visible = false
      mesh.userData.recomputeNormals = dm.recomputeNormals
      mesh.userData.dsonMesh = dm
      // surface names by material slot, which material presets address
      mesh.userData.dsonSurfaces = dm.materialGroups
      if (simKind) {
        const mats = Array.isArray(materials) ? materials : [materials]
        const overrides = new Map<string, Map<string, Channel>>()
        dm.materialGroups.forEach((name, i) => {
          const ch = mats[i]?.userData?.dsonChannels as Map<string, Channel> | undefined
          if (ch) overrides.set(name, ch)
        })
        const dforce = buildDforce(doc, gres.doc, node.id, String(g.id ?? ''), geo, overrides)
        if (dforce) mesh.userData.dforce = dforce
      }
      // morphs only ever target unshared geometry
      out.push({
        mesh,
        bones,
        figureMesh: shared ? null : { mesh, dson: dm, geometryKey, owners: [node.id, g.id] },
        graft: item ? parseGraft(geo) : null,
        rigidity: item ? parseRigidity(geo, dm.dsonVertexCount) : null,
      })
    }
    return out
  }

  root.updateMatrixWorld(true)
  for (const { mesh, bones } of skinned) mesh.bind(new THREE.Skeleton(bones), mesh.matrixWorld)

  // ---- morphs
  const morphs = new MorphSet()
  // The main figure's dials run through its formulas (pose/FigureDriver): a character preset's
  // controller drives shape morphs, an expression drives face bones, a body shape moves the joints.
  const mainMeshes = mainNode && !attach ? meshes.filter((fm) => fm.owners[0] === mainNode) : []
  const mainOwners = new Set<string>([...(mainNode ? [mainNode] : []), ...mainMeshes.flatMap((fm) => fm.owners)])
  /** Installed morph files of the main figure: modifier id (lowercase) -> file. */
  const morphIndex = new Map<string, string>()
  const driver = mainMeshes.length
    ? new FigureDriver(morphs, {
        doc: (f) => store.load(f),
        targets: (d, f) => morphsFromDoc(d, f, meshes, mainMeshes),
        find: (id) => morphIndex.get(id.toLowerCase()),
      })
    : null
  morphs.driver = driver
  morphs.onError = (name, e) => {
    if (!(e instanceof MissingFileError)) warn(`Morph ${name}: ${(e as Error).message}`)
  }

  // every morph installed for the main figure, parsed on first use; listed first, so the morphs
  // the scene's formulas name can be found
  let morphFiles: string[] = []
  if (!attach && library instanceof FolderSource && figureFiles.length) {
    const base = figureFiles[0].split('/').slice(0, -1).join('/')
    try {
      progress('Indexing morphs')
      const perDir = await Promise.all(library.dirs.map((d) => listFiles(d, `${base}/Morphs`, ['.dsf'])))
      const found = [...new Set(perDir.flat())]
      morphFiles = found
      for (const f of found) {
        const stem = f.split('/').pop()!.replace(/\.dsf$/i, '')
        morphIndex.set(stem.toLowerCase(), f)
        if (HIDDEN_MORPH.test(stem)) continue
        morphs.addLazy(stem, driver ? driver.loader(f, stem) : () => loadMorphFile(store, f, meshes), { group: groupFromPath(f) })
      }
    } catch {
      // no Morphs folder: fine
    }
  }
  checkpoint()
  timer.mark('index morphs')

  const ownerOf = (m: Json) => parseRef(m.parent ?? '', file)?.id ?? ''
  const mainApplied = driver ? applied.filter((m) => mainOwners.has(ownerOf(m))) : []
  const otherApplied = applied.filter((m) => !mainApplied.includes(m))
  if (driver && mainApplied.length) {
    progress('Resolving character morphs')
    const dials: [string, number][] = []
    for (const m of mainApplied) {
      const ref = parseRef(m.url, file)
      if (!ref?.id) continue
      store.load(ref.file).catch(() => {})
      if (!morphs.has(ref.id)) morphs.addLazy(ref.id, driver.loader(ref.file, ref.id), { group: groupFromPath(ref.file) })
      dials.push([ref.id, channelValue(m.channel, 0)])
    }
    // each dial's file loads, its formulas name more, and so on until nothing new is needed
    morphs.setMany(dials)
    await driver.settled()
  }

  // other figures' and props' dials: their controllers are followed through linear formulas
  if (otherApplied.length) progress('Resolving character morphs')
  // resolved concurrently (each walks its own chain of files), summed in the original order
  const driven = await Promise.all(
    otherApplied.map(async (m) => {
      const ref = parseRef(m.url, file)
      if (!ref?.id) return []
      const owner = parseRef(m.parent ?? '', file)?.id ?? ''
      try {
        return (await drivenMorphs(store, ref.file, ref.id, channelValue(m.channel, 0))).map((d) => ({ ...d, owner }))
      } catch (e) {
        if (!(e instanceof MissingFileError)) warn(`Morph ${ref.id}: ${(e as Error).message}`)
        return []
      }
    }),
  )
  // summed per owner: six copies of a box each open their own lid
  const totals = new Map<string, { owner: string; file: string; id: string; value: number }>()
  for (const d of driven.flat()) {
    const key = `${d.owner}|${d.file}#${d.id}`.toLowerCase()
    const t = totals.get(key)
    if (t) t.value += d.weight
    else totals.set(key, { owner: d.owner, file: d.file, id: d.id, value: d.weight })
  }
  const files = new Map<string, { owner: string; file: string; wanted: { id: string; value: number }[] }>()
  for (const t of totals.values()) {
    if (t.value === 0) continue
    const key = `${t.owner}|${t.file}`
    let f = files.get(key)
    if (!f) files.set(key, (f = { owner: t.owner, file: t.file, wanted: [] }))
    f.wanted.push({ id: t.id, value: t.value })
  }
  // fetch every morph file at once; they're applied one by one below as each arrives
  for (const f of files.values()) store.load(f.file).catch(() => {})
  // one slider per morph, unless owners set it to different values: those get one each
  const sliderValues = new Map<string, number>()
  let mi = 0
  for (const { owner, file: mfile, wanted } of files.values()) {
    progress(`Applying character morphs ${++mi}/${files.size}`)
    try {
      const mdoc = await store.load(mfile)
      const own = meshes.filter((fm) => fm.owners.includes(owner))
      for (const m of await morphsFromDoc(mdoc, mfile, meshes, own.length ? own : undefined)) {
        const w = wanted.find((x) => x.id === m.id)
        if (!w) continue
        const prev = sliderValues.get(m.id)
        const item = itemOf.get(owner)
        let name = prev === undefined || prev === w.value ? m.id : `${m.id} (${owner})`
        // a wearable's own dials get names of their own, unless they are copies of a figure morph
        if (attach && item && !attach.morphs.has(m.id)) name = `${m.id}@${item.key}`
        sliderValues.set(name, w.value)
        item?.morphIds.set(m.id.toLowerCase(), name)
        for (const part of m.parts) {
          const label = name === m.id || item ? part.label : `${part.label ?? m.id} (${owner})`
          morphs.addCpuTarget(name, part.mesh, part.target, {
            value: w.value,
            label,
            min: part.min,
            max: part.max,
            group: item ? item.label : groupFromPath(mfile),
            // an item's copy of a figure corrective the figure doesn't have: set by the file, not a dial
            hidden: !!item && name !== m.id && HIDDEN_MORPH.test(m.id),
          })
        }
      }
    } catch (e) {
      if (!(e instanceof MissingFileError)) warn(`Morph file ${mfile.split('/').pop()}: ${(e as Error).message}`)
    }
  }
  checkpoint()
  timer.mark('scene morphs')

  morphs.flush()
  morphs.sort()

  // ---- worn items: fitted to the body's morphs, and their own morphs as sliders
  const body = attach ? attach.figure.body : mainNode ? (meshes.find((fm) => fm.owners.includes(mainNode!)) ?? null) : null
  if (body && itemParts.length) {
    progress('Fitting clothing')
    const figureMorphs = attach?.morphs ?? morphs
    const listed = new Map<string, Promise<Map<string, string>>>()
    // an item's Morphs folder: stem (lowercase) -> file
    const ownMorphs = (defFile: string | null): Promise<Map<string, string>> => {
      if (!defFile || !(library instanceof FolderSource)) return Promise.resolve(new Map())
      const dir = `${defFile.split('/').slice(0, -1).join('/')}/Morphs`
      let p = listed.get(dir)
      if (!p) {
        p = Promise.all(library.dirs.map((d) => listFiles(d, dir, ['.dsf']).catch(() => [] as string[]))).then((per) => {
          const out = new Map<string, string>()
          for (const f of per.flat()) out.set(f.split('/').pop()!.replace(/\.dsf$/i, '').toLowerCase(), f)
          return out
        })
        listed.set(dir, p)
      }
      return p
    }
    await Promise.all(
      itemParts.map(async ({ item, fm, conforms, graft, rigidity, defFile }) => {
        const own = await ownMorphs(defFile)
        if (conforms) {
          item.followers.push(
            followerFor(body, fm, {
              graft,
              rigidity,
              own: (channel) => {
                // DAZ's morph tools tag each file's modifier id with a hex suffix ("Mirel Head-0xa98947a"
                // on the body, "-0xa989482" on the eyes); the copies share the name and the file stem
                const f = own.get(channel.toLowerCase()) ?? own.get(channel.replace(/-0x[0-9a-f]+$/i, '').toLowerCase())
                if (!f) return null
                return loadMorphFile(store, f, [fm]).then((parts) =>
                  parts.filter((p) => p.mesh === fm.mesh && targetFits(p.target, fm.dson.dsonVertexCount)).map((p) => p.target),
                )
              },
            }),
          )
          if (graft?.hidden.length) item.hiddenPolys = [...(item.hiddenPolys ?? []), ...graft.hidden]
        }
        // morphs that aren't copies of a figure morph: fit adjustments ("Loosen Neck") and styles
        for (const [stem, f] of own) {
          const id = f.split('/').pop()!.replace(/\.dsf$/i, '')
          if (figureMorphs.has(id) || HIDDEN_MORPH.test(id) || !isAdjustment(id)) continue
          const name = `${id}@${item.key}`
          if (morphs.has(name)) continue
          morphs.addLazy(name, () => loadMorphFile(store, f, [fm]), { group: item.label, label: prettyMorphName(id) })
          item.channels.push(name)
          item.morphIds.set(stem, name)
        }
      }),
    )
    // a scene's items fit now; a wearable's once the wardrobe has merged its morphs into the figure's
    if (!attach)
      for (const item of items) {
        for (const f of item.followers) morphs.addFollower(f)
        if (item.hiddenPolys) setHiddenPolygons(body.dson, item.key, item.hiddenPolys)
      }
    morphs.sort()
    checkpoint()
    timer.mark('fit items')
  }

  // posing for the main figure; other figures (conforming clothing) follow its bones by name
  let rig: PoseRig | undefined
  if (rigs.length && !attach) {
    // joint correctives: the figure's base corrective morphs and the "JCMs On" switch they read,
    // whose formulas join the figure's on the first pose change
    const correctiveFiles = morphFiles.filter((f) => /\/Base Correctives\//i.test(f) || /\/BaseJointCorrectives\.dsf$/i.test(f))
    const loadCorrectives =
      driver && correctiveFiles.length
        ? async () => {
            await Promise.all(
              correctiveFiles.map(async (f) => {
                let d: Json
                try {
                  d = await store.load(f)
                } catch {
                  return
                }
                driver.graph.addDoc(d, f)
                for (const m of await morphsFromDoc(d, f, meshes, mainMeshes)) {
                  if (morphs.has(m.id)) continue
                  for (const part of m.parts) morphs.addCpuTarget(m.id, part.mesh, part.target, { label: part.label, group: 'Joint correctives', hidden: true })
                }
              }),
            )
          }
        : undefined
    const poseRig = new PoseRig(rigs[0], rigs.slice(1), morphs, loadCorrectives)
    rig = poseRig
    if (driver) {
      driver.rig = poseRig
      poseRig.driver = driver
      // the viewer takes this over; until then the figure's own skins re-bind
      poseRig.onRest = () => poseRig.rebind(skinned.map((s) => s.mesh))
      // a character's scene file stores its joints where its shape put them; a bare figure's are the base's
      if (mainNode && previewCenters.has(mainNode)) driver.captureBaseline()
      driver.update()
      await driver.settled()
    }
  }

  checkpoint()
  timer.mark('pose rig')

  const missing = [...store.missing]
  if (!built) {
    if (missing.length) throw new Error(missingMessage(root.name, missing))
    throw new Error(skipped.length ? `No geometry could be built from this file. ${skipped.slice(0, 3).join('; ')}` : 'No geometry could be built from this file.')
  }
  if (missing.length) warn(missingMessage(root.name, missing))
  const mainRig = mainNode ? rigOf.get(mainNode) : undefined
  const figure: DsonFigure | null = !attach && mainNode && mainRig && body ? { library, group: instanceGroups.get(mainNode)!, rig: mainRig, body } : null
  // a wearable is built in figure space (cm) and goes under the figure, which is already scaled
  const conformTarget = conformTargetOf(doc)
  const footPose = footChannels(doc.scene?.animations)
  for (const item of items) {
    item.conformTarget = conformTarget
    item.footPose = footPose
  }

  return { root, animations: [], morphs, rig, materialsFinal: true, unitsCm: !attach, dson: { figure, items }, lighting: sceneLighting(doc) }
}

/** An item morph whose deltas address vertices the item does not have belongs to another generation. */
function targetFits(t: { indices: ArrayLike<number>; cage?: { indices: ArrayLike<number> } }, count: number): boolean {
  const idx = t.cage?.indices ?? t.indices
  for (let i = 0; i < idx.length; i++) if (idx[i] >= count) return false
  return true
}

/**
 * Joint centres for an item's skeleton. Attaching, the figure's own centres win, so the item
 * binds where a character's shape moved the joints; in a scene file the centres it recorded do,
 * and the figure's fill in the rest.
 */
export function fitCenters(nodeLibrary: Json[], own: Map<string, [number, number, number]> | undefined, figure: Rig, preferFigure: boolean) {
  const out = new Map(own ?? [])
  const names = [...figure.bones.values()].map((b) => b.name)
  for (const n of nodeLibrary) {
    if (n?.type !== 'bone' || (!preferFigure && out.has(n.id))) continue
    let b = findBone(figure, n.id) ?? (n.name ? findBone(figure, n.name) : undefined)
    if (!b && n.name) {
      const alias = matchBone(String(n.name), names)
      if (alias) b = findBone(figure, alias)
    }
    const c = (b?.userData.dson as JointData | undefined)?.center
    if (c) out.set(n.id, c)
  }
  return out
}

/**
 * Whether an item morph that has no figure morph of the same name is worth a slider. Fit
 * adjustments and styles are; follow copies of figure morphs that aren't installed are not.
 */
function isAdjustment(id: string): boolean {
  return !/(^|_)(bs|cbs|ctrl|jcm|pjcm|facs)_/i.test(id) || /loosen|expand|tighten|shrink|adjust|collision|smooth|length|style|open|close|fit(?!ness)/i.test(id)
}

/** "body_bs_LoosenNeck" -> "Loosen Neck"; the morph's own label replaces it once loaded. */
function prettyMorphName(id: string): string {
  return id
    .replace(/^(body|head|facs)_(bs|ctrl)_/i, '')
    .replace(/_+/g, ' ')
    .replace(/([a-z])([A-Z])/g, '$1 $2')
    .trim()
}

/** Explains which installed product is missing, since "file not found" alone doesn't say what to do. */
function missingMessage(fileName: string, missing: string[]): string {
  const name = fileName.replace(/\.(duf|dsf)$/i, '')
  const products = productsFor(missing)
  const baseFile = missing.find(isBaseFigureFile)
  const sample = missing.slice(0, 2).join(', ') + (missing.length > 2 ? ` and ${missing.length - 2} more` : '')
  if (products.length) {
    const figure = baseFile ? `the ${baseProductFor(baseFile)!.figure} base figure` : 'base figure files'
    return `${name} needs ${figure}, which isn't installed. Install ${products.join(' and ')} (free from DAZ 3D) with Assets › Install archives. Missing: ${sample}.`
  }
  return `${name} needs ${missing.length} library file${missing.length === 1 ? '' : 's'} that aren't installed in the assets folder or the DAZ library: ${sample}.`
}
