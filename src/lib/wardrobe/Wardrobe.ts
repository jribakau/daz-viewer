// What a natively loaded DAZ figure wears. Puts clothing, hair, anatomy and hand props on the
// figure (conformed to its skeleton and fitted to its morphs), takes them off again, and applies
// DAZ presets to whichever worn item they were made for: material presets (colour and texture
// variants), shape and property presets (sleeves rolled up, fit adjustments), hair styles.
//
// DAZ Studio applies presets to the selected node. Here the preset picks its own target: the worn
// item (or the figure) whose surfaces and morphs it names most, so applying one needs no selection.

import * as THREE from 'three/webgpu'
import { loadModel, modelStats, type LoadedModel, type LoadRequest } from '../loaders'
import { boneMount, findBone, textureGetter, type DsonFigure, type DsonItem } from '../loaders/dson/figure'
import { setHiddenPolygons } from '../loaders/dson/geometry'
import { buildMaterial, collectChannels, collectImages, type Channel } from '../loaders/dson/materials'
import { resolveEmission } from '../loaders/dson/emission'
import type { Json } from '../loaders/dson/parse'
import { createLoadContext, disposeObject, downsizeTextures, materialTextures } from '../viewer/Textures'
import { fixColorSpaces } from '../materials/convert'
import { fitItem, type FitDetail } from './fit/fit'
import { Dforce } from '../dforce/Dforce'
import { retargetFootPose } from './fit/heel'

export type ItemKind = 'Clothing' | 'Hair' | 'Anatomy' | 'Prop'

export interface WornItem extends DsonItem {
  id: number
  /** Library path it was worn from; null for items that came with the figure's own file. */
  rel: string | null
  kind: ItemKind
  visible: boolean
  /** Foot channels the item set on the figure (a heel), and the values they had before. */
  footSet?: { bone: string; kind: 'rotation'; axis: string; value: number; before: number }[]
}

/** What loads need besides the file: the same options a model load takes. */
export type LoadEnv = Omit<LoadRequest, 'rel' | 'attach'>

export interface WearResult {
  items: WornItem[]
  /** Items taken off because the new ones are the same garment (an outfit re-adding a worn piece). */
  replaced: WornItem[]
  /** Share of the items' bones that found a figure bone: low means it was made for another figure. */
  fit: number
  /** Set when the outfit was made for a different Genesis generation than the figure wearing it. */
  fitDetail: FitDetail | null
  /** Figure bones a hand prop names that this figure doesn't have. */
  missingBones: string[]
  warnings: string[]
  /** Resolves once the items' textures have arrived, with the warnings they raised (loadModel). */
  textures: Promise<string[]>
}

export interface PresetResult {
  /** What it changed: worn items, and null for the figure itself. */
  targets: (WornItem | null)[]
  materials: number
  morphs: number
  /** Animations left for the pose rig: bone channels of the figure. */
  pose: Json[]
  /** The materials the preset replaced, each with its new one, and whether they use the same images. */
  swaps: { from: THREE.Material; to: THREE.Material; sameImages: boolean }[]
}

let nextId = 1

/** An image_library id from a preset's image value, which is a URI fragment ("#Eye%20Normal%205-1"). */
function imageId(value: string): string {
  const id = value.replace(/^#/, '')
  try {
    return decodeURIComponent(id)
  } catch {
    return id
  }
}

function kindOf(rel: string | null, item: DsonItem): ItemKind {
  const path = `${rel ?? ''}/${item.label}`.toLowerCase()
  if (item.objects.some((o) => o.bone)) return 'Prop'
  if (/\/hair\/|\bhair\b|brow|lash/.test(path) && !/\/anatomy\//.test(path)) return 'Hair'
  if (/\/anatomy\/|\beyes?\b|mouth|tear|genital|anatomical|teeth/.test(path)) return 'Anatomy'
  return 'Clothing'
}

/** DSON node names from a mesh's node up through its parents, nearest first (as loadDson names the groups). */
function nodeChain(mesh: THREE.Object3D): string[] {
  const out: string[] = []
  for (let o = mesh.parent; o; o = o.parent) if (typeof o.userData.dsonNode === 'string') out.push(o.userData.dsonNode)
  return out
}

export class Wardrobe {
  items: WornItem[] = []
  /** Drapes dynamic surfaces on the current pose. */
  readonly dforce: Dforce
  private wears = 0

  constructor(
    private model: LoadedModel,
    readonly figure: DsonFigure,
    /** The figure's folder under People, e.g. "Genesis 9": where its clothing lives in the library. */
    readonly figureFolder: string,
  ) {
    this.dforce = new Dforce(() => ({ morphs: this.model.morphs, figure: this.figure, items: this.items }))
    for (const it of model.dson?.items ?? []) this.items.push(this.record(it, null))
  }

  private record(it: DsonItem, rel: string | null): WornItem {
    return Object.assign(it, { id: nextId++, rel, kind: kindOf(rel, it), visible: true })
  }

  /** The worn item loaded from `rel`, if any. */
  wearing(rel: string): WornItem | undefined {
    const r = rel.toLowerCase()
    return this.items.find((i) => i.rel?.toLowerCase() === r)
  }

  /** Loads a wearable .duf and puts it on the figure. */
  async wear(rel: string, env: LoadEnv): Promise<WearResult> {
    const key = `w${++this.wears}`
    const loaded = await loadModel({ ...env, rel, attach: { figure: this.figure, morphs: this.model.morphs, key } })
    // from here on it changes the figure: a wear nobody wants any more (the figure is being
    // replaced) stops, and frees what it built
    const unwanted = () => {
      if (!env.signal?.aborted) return
      disposeObject(loaded.root)
      env.signal.throwIfAborted()
    }
    unwanted()
    const built = loaded.dson?.items ?? []
    if (!built.length) throw new Error('nothing in this file can be worn')
    const morphs = this.model.morphs
    // the same garment again replaces the worn one: the newer copy carries the file's fit settings
    const sources = new Set(built.flatMap((it) => [...it.sources]))
    const replaced = this.items.filter((i) => [...i.sources].some((src) => sources.has(src)))
    for (const old of replaced) this.remove(old)
    // the item's dials first: its copies of figure morphs join the figure's, then it is fitted
    morphs.absorb(loaded.morphs)
    const out: WornItem[] = []
    const missingBones: string[] = []
    let matched = 0
    let total = 0
    let fitDetail: FitDetail | null = null
    const library = env.library ?? env.source
    for (const it of built) {
      const detail = await fitItem(it, { rel, figureFolder: this.figureFolder, figure: this.figure, library, morphs })
      unwanted()
      if (detail) fitDetail = detail
      for (const o of it.objects) {
        const bone = o.bone ? findBone(this.figure.rig, o.bone) : undefined
        if (o.bone && !bone) missingBones.push(o.bone)
        if (bone) {
          const mount = boneMount(bone)
          mount.add(o.object)
          o.object = mount
        } else this.figure.group.add(o.object)
      }
      const n = it.rigs.reduce((s, r) => s + r.bones.size, 0)
      if (n && this.model.rig) {
        matched += this.model.rig.addFollowers(it.rigs, detail ?? undefined) * n
        total += n
      }
      const footSet = detail ? this.poseFeet(it) : undefined
      for (const f of it.followers) morphs.addFollower(f)
      if (it.hiddenPolys) setHiddenPolygons(this.figure.body.dson, it.key, it.hiddenPolys)
      out.push(Object.assign(this.record(it, rel), { footSet }))
    }
    this.figure.group.updateMatrixWorld(true)
    morphs.sort()
    this.items.push(...out)
    this.model.stats = modelStats(this.model.root)
    this.dforce.poke()
    return { items: out, replaced, fit: total ? matched / total : 1, fitDetail, missingBones, warnings: loaded.warnings, textures: loaded.textures }
  }

  /**
   * A heel's file poses the figure's feet, as DAZ Studio applies its scene animations to the
   * figure it goes on. Only a refitted item takes it: the refit moves the shoe's bones onto the
   * figure's joints, flattening a heel whose rest is its pointed shape, and the pose points it
   * again. A same-generation heel keeps its rest shape, which the pose would turn a second time.
   * Returns what it set, so taking the shoe off can put the feet back.
   */
  private poseFeet(it: DsonItem): WornItem['footSet'] {
    const rig = this.model.rig
    if (!rig || !it.footPose.length) return undefined
    const names = [...this.figure.rig.bones.values()].map((b) => b.name)
    const set: NonNullable<WornItem['footSet']> = []
    for (const c of retargetFootPose(it.footPose, names)) {
      const pb = rig.get(c.bone)
      const a = pb && rig.axis(pb, c.kind, c.axis)
      if (a) set.push({ ...c, before: a.value })
    }
    if (!set.length) return undefined
    rig.setMany(set)
    // what the rig kept after its limits, so undoing compares like with like
    for (const c of set) c.value = rig.axis(rig.get(c.bone)!, c.kind, c.axis)!.value
    return set
  }

  /** Puts the feet back where they were before `item` posed them, unless they were moved since. */
  private unposeFeet(item: WornItem) {
    const rig = this.model.rig
    if (!rig || !item.footSet) return
    const back = item.footSet.filter((c) => {
      const pb = rig.get(c.bone)
      return pb && rig.axis(pb, c.kind, c.axis)?.value === c.value
    })
    if (back.length) rig.setMany(back.map((c) => ({ bone: c.bone, kind: c.kind, axis: c.axis, value: c.before })))
    item.footSet = undefined
  }

  /** Takes an item off and frees what nothing else uses. */
  remove(item: WornItem) {
    if (!this.items.includes(item)) return
    this.dforce.cancel()
    this.items = this.items.filter((i) => i !== item)
    const objects = item.objects.map((o) => o.object)
    for (const o of objects) o.removeFromParent()
    // the bone mount a prop hung from is the object itself; nothing else to unhook
    this.model.rig?.removeFollowers(item.rigs)
    this.unposeFeet(item)
    this.model.morphs.removeChannels(item.channels)
    this.model.morphs.removeMeshes(item.meshes)
    if (item.hiddenPolys) setHiddenPolygons(this.figure.body.dson, item.key, null)
    disposeUnused(objects, this.model.root)
    this.model.stats = modelStats(this.model.root)
    this.dforce.poke()
  }

  setVisible(item: WornItem, visible: boolean): THREE.Object3D[] {
    item.visible = visible
    const objects = item.objects.map((o) => o.object)
    for (const o of objects) o.visible = visible
    // a hidden geograft gives the body its own surface back
    if (item.hiddenPolys) setHiddenPolygons(this.figure.body.dson, item.key, visible ? item.hiddenPolys : null)
    return objects
  }

  // ---------------------------------------------------------------- presets

  /**
   * Applies a material, shape, property or pose preset (.duf `scene.animations`) to the item it
   * fits. Material channels and morph values are handled here; bone channels are returned for the
   * pose rig, which applies them when the target is the figure.
   */
  async applyPreset(doc: Json, file: string, env: LoadEnv): Promise<PresetResult> {
    const anims = ((doc?.scene?.animations ?? []) as Json[]).filter((a) => typeof a?.url === 'string' && Array.isArray(a.keys) && a.keys.length)
    const valueOf = (a: Json) => a.keys[a.keys.length - 1]?.[1]
    const matEdits: { node: string; chain: string[]; material: string; channel: string; field: 'value' | 'image_file' | 'image'; value: unknown }[] = []
    const morphEdits: { node: string; id: string; value: number }[] = []
    const rest: Json[] = []
    const dec = (s: string) => {
      try {
        return decodeURIComponent(s)
      } catch {
        return s
      }
    }
    // "name://@selection", "name://@selection/Node:", "Node" -> "" (the selection) or the node name
    const nodeName = (s: string) => dec(s.replace(/^name:\/\/@selection\/?/, '').replace(/:$/, ''))
    // The preset's own nodes: an animation addresses one by its id here, and the node names the
    // loaded node it means, and its parent. Two nodes can share a name (a strand hair's hidden
    // growth cap and its visible cap, one under the other), so the parents tell them apart.
    const presetNodes = new Map<string, { name: string; parent: string }>()
    for (const n of (doc?.scene?.nodes ?? []) as Json[]) {
      if (typeof n?.id !== 'string') continue
      const name = typeof n.url === 'string' && n.url.startsWith('name://') ? nodeName(n.url) : String(n.name ?? n.id)
      presetNodes.set(n.id, { name, parent: typeof n.parent === 'string' ? dec(n.parent.replace(/^#/, '')) : '' })
    }
    /** The addressed node's name, then its parents' up to the selection; empty for the selection itself. */
    const chainOf = (ref: string): string[] => {
      const out: string[] = []
      const seen = new Set<string>()
      for (let id = dec(ref); id && !seen.has(id); ) {
        seen.add(id)
        const n = presetNodes.get(id)
        const name = n ? n.name : nodeName(id)
        if (!name) break
        out.push(name)
        if (!n) break
        id = n.parent
      }
      return out
    }
    for (const a of anims) {
      const url = a.url as string
      let m = /^(.*?)#materials\/([^:]+):\?(.+)$/.exec(url)
      if (m) {
        const segs = m[3].split('/').map(dec)
        const [channel, field, extra] = segs[0] === 'extra' ? [segs[3], segs[4], segs[5]] : [segs[0], segs[1], segs[2]]
        if (channel && extra === undefined && (field === 'value' || field === 'image_file' || field === 'image')) {
          const chain = chainOf(m[1])
          matEdits.push({ node: chain[0] ?? '', chain, material: dec(m[2]), channel, field, value: valueOf(a) })
        }
        continue
      }
      m = /^(name:\/\/@selection[^#]*)#([^:?]+):\?value(?:\/value)?$/.exec(url) ?? /^([^:/#]+):\/[^#]*#([^?]+)\?value(?:\/value)?$/.exec(url)
      if (m && typeof valueOf(a) === 'number') {
        morphEdits.push({ node: nodeName(m[1]), id: dec(m[2]), value: valueOf(a) })
        continue
      }
      rest.push(a)
    }

    // the selection: whichever item (or the figure) the preset's surfaces and morphs name most
    const figureNode = String(this.figure.group.userData.dsonNode ?? '')
    const surfaces = (meshes: THREE.Mesh[]) => new Set(meshes.flatMap((m) => (m.userData.dsonSurfaces as string[] | undefined) ?? []))
    const figureMeshes = this.figureMeshes()
    const score = (item: WornItem | null) => {
      const names = surfaces(item ? item.meshes : figureMeshes)
      let n = new Set(matEdits.filter((e) => !e.node && names.has(e.material)).map((e) => e.material)).size
      for (const e of morphEdits) if (!e.node && this.morphChannel(item, e.id)) n++
      return n
    }
    let selection: WornItem | null = null
    let best = score(null)
    // the most recently worn item wins a tie with an older one, as if it were still selected
    for (const item of [...this.items].reverse()) {
      const s = score(item)
      if (s > best) (best = s), (selection = item)
    }
    const targetOf = (node: string): WornItem | null | undefined => {
      if (!node) return selection
      if (node === figureNode) return null
      return this.items.find((i) => i.nodeNames.has(node))
    }

    const hit = new Set<WornItem | null>()

    // morphs
    let morphs = 0
    const values: [string, number][] = []
    for (const e of morphEdits) {
      const target = targetOf(e.node)
      if (target === undefined) continue
      const name = this.morphChannel(target, e.id)
      if (!name) continue
      values.push([name, e.value])
      hit.add(target)
    }
    if (values.length) {
      this.model.morphs.setMany(values)
      morphs = values.length
    }

    // materials
    let materials = 0
    const swaps: PresetResult['swaps'] = []
    if (matEdits.length) {
      const images = new Map<string, string>()
      collectImages(doc, images)
      const ctx = createLoadContext(this.figure.library, env.fallbacks, undefined, env.maxTextureSize)
      const tex = textureGetter(this.figure.library, ctx, env)
      // per target, node and surface: the channel overrides, as a material definition collectChannels reads
      type NodeEdits = { chain: string[]; bySurface: Map<string, Map<string, Json>> }
      const defs = new Map<WornItem | null, NodeEdits[]>()
      for (const e of matEdits) {
        const target = targetOf(e.node)
        if (target === undefined) continue
        let list = defs.get(target)
        if (!list) defs.set(target, (list = []))
        const key = e.chain.join('/')
        let entry = list.find((x) => x.chain.join('/') === key)
        if (!entry) list.push((entry = { chain: e.chain, bySurface: new Map() }))
        let chans = entry.bySurface.get(e.material)
        if (!chans) entry.bySurface.set(e.material, (chans = new Map()))
        const c = chans.get(e.channel) ?? { id: e.channel }
        if (e.field === 'value') c.current_value = e.value
        else if (e.field === 'image_file') c.image_file = typeof e.value === 'string' ? e.value : ''
        // an image by image_library id, or null to remove the map
        else c.image_file = typeof e.value === 'string' ? (images.get(imageId(e.value)) ?? e.value) : ''
        chans.set(e.channel, c)
      }
      const replaced = new Set<THREE.Material>()
      const touched: THREE.Mesh[] = []
      for (const [target, list] of defs) {
        const meshes = target ? target.meshes : figureMeshes
        // the node names from each mesh's node up, as the preset spells them; an edit reaches the
        // meshes whose names agree with its node's as far as both go, or every mesh when none does
        const chainOfMesh = new Map(meshes.map((mesh) => [mesh, nodeChain(mesh)] as const))
        const agrees = (chain: string[], mine: string[]) => chain.every((n, i) => i >= mine.length || mine[i] === n)
        const reach = new Map(
          list.map((x) => {
            const hit = meshes.filter((mesh) => agrees(x.chain, chainOfMesh.get(mesh)!))
            return [x, hit.length ? new Set(hit) : null] as const
          }),
        )
        const built = new Map<THREE.Material, Map<string, THREE.Material>>()
        for (const mesh of meshes) {
          const names = mesh.userData.dsonSurfaces as string[] | undefined
          if (!names || !Array.isArray(mesh.material)) continue
          const mine = list.filter((x) => reach.get(x)?.has(mesh) ?? true)
          let changed = false
          const mats = mesh.material.map((old, i) => {
            // every edit for this surface that reaches this mesh, later nodes over earlier
            const parts = mine.filter((x) => x.bySurface.has(names[i]))
            const base = old.userData.dsonChannels as Map<string, Channel> | undefined
            if (!parts.length || !base) return old
            const chans = new Map<string, Json>()
            for (const x of parts) for (const [k, c] of x.bySurface.get(names[i])!) chans.set(k, { ...chans.get(k), ...c })
            let perOld = built.get(old)
            if (!perOld) built.set(old, (perOld = new Map()))
            const key = `${names[i]}|${parts.map((x) => list.indexOf(x)).join(',')}`
            let m = perOld.get(key)
            if (!m) {
              const ch = new Map(base)
              collectChannels({ extra: [{ channels: [...chans.values()].map((c) => ({ channel: c })) }] }, ch, images, file)
              m = buildMaterial(names[i], ch, tex)
              m.userData.dsonChannels = ch
              resolveEmission(m, old, this.model.root)
              perOld.set(key, m)
              materials++
              // an image changes only through an image_file edit: the rest are numbers
              swaps.push({ from: old, to: m, sameImages: ![...chans.values()].some((c) => 'image_file' in c) })
            }
            replaced.add(old)
            changed = true
            return m
          })
          if (changed) {
            mesh.material = mats
            touched.push(mesh)
            hit.add(target)
          }
        }
      }
      await ctx.settled()
      for (const mesh of touched) {
        fixColorSpaces(mesh)
        await downsizeTextures(mesh, env.maxTextureSize)
      }
      disposeMaterials(replaced, this.model.root)
    }
    const pose = selection === null ? rest : []
    if (pose.length) hit.add(null)
    return { targets: [...hit], materials, morphs, pose, swaps }
  }

  /** The figure's own meshes: everything under the figure that no worn item owns. */
  private figureMeshes(): THREE.Mesh[] {
    const owned = new Set(this.items.flatMap((i) => i.meshes))
    const out: THREE.Mesh[] = []
    this.figure.group.traverse((o) => {
      if ((o as THREE.Mesh).isMesh && !owned.has(o as THREE.Mesh)) out.push(o as THREE.Mesh)
    })
    return out
  }

  /** The channel a preset's morph id means on an item (its own morphs) or the figure. */
  private morphChannel(item: WornItem | null, id: string): string | null {
    if (item) return item.morphIds.get(id.toLowerCase()) ?? null
    return this.model.morphs.has(id) ? id : null
  }
}

/** Everything a hierarchy uses: geometries, materials and textures. */
function resources(roots: THREE.Object3D[]) {
  const geometries = new Set<THREE.BufferGeometry>()
  const materials = new Set<THREE.Material>()
  for (const r of roots)
    r.traverse((o) => {
      const mesh = o as THREE.Mesh
      if (!mesh.isMesh) return
      geometries.add(mesh.geometry)
      for (const m of Array.isArray(mesh.material) ? mesh.material : [mesh.material]) if (m) materials.add(m)
    })
  const textures = new Set<THREE.Texture>()
  for (const m of materials) for (const t of materialTextures(m)) textures.add(t)
  return { geometries, materials, textures }
}

/** Disposes what `removed` used and `kept` doesn't: one load's items can share materials and textures. */
function disposeUnused(removed: THREE.Object3D[], kept: THREE.Object3D) {
  const gone = resources(removed)
  const live = resources([kept])
  for (const g of gone.geometries) if (!live.geometries.has(g)) g.dispose()
  for (const r of removed)
    r.traverse((o) => {
      const sk = (o as THREE.SkinnedMesh).skeleton
      if (sk) sk.dispose()
    })
  disposeMaterials(gone.materials, kept, live)
}

function disposeMaterials(materials: Iterable<THREE.Material>, kept: THREE.Object3D, live = resources([kept])) {
  for (const m of materials) {
    if (live.materials.has(m)) continue
    for (const t of materialTextures(m)) {
      if (live.textures.has(t)) continue
      live.textures.add(t) // dispose each texture once
      const img = t.image as ImageBitmap | null
      if (img && typeof img.close === 'function') img.close()
      t.dispose()
    }
    m.dispose()
  }
}
