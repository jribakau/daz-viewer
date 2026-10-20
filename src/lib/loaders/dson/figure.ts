// Native DAZ loader. Reads a .duf scene/character file (or a bare .dsf asset) from the content
// library and builds three.js meshes with UVs, smooth seam-free normals, skeleton and skin
// weights, Iray Uber materials, and morphs (applied scene values eagerly, the rest lazily).
//
// Posing: the main figure gets a PoseRig (bone channels with limits, pose presets, joint
// correctives); conforming clothing bones follow it by name.
//
// Not covered: subdivision (DAZ renders figures at SubD 2; this shows the base cage) and
// auto-fitting clothing to shape morphs.

import * as THREE from 'three/webgpu'
import type { LoadRequest, RawLoad } from '../index'
import type { LoadContext } from '../../viewer/Textures'
import { FolderSource, findFiles } from '../../ipc'
import { MorphSet } from '../../morphs/MorphSet'
import { DsonStore, MissingFileError, parseRef, channelValue, vec3Channel, type Json } from './parse'
import { baseProductFor, isBaseFigureFile, productsFor } from './products'
import { describePreset, PresetFileError } from './presets'
import { buildGeometry, copyDsonMesh, parseUvSet, type DsonMesh, type UvSet } from './geometry'
import { buildRig, applySkin, type Rig } from './skin'
import { collectChannels, collectImages, buildMaterial, materialKey, type Channel, type TextureGetter } from './materials'
import { morphsFromDoc, loadMorphFile, drivenMorphs, groupFromPath, HIDDEN_MORPH, type FigureMesh } from './morphs'
import { PoseRig, threeOrder, type Correctives } from '../../pose/PoseRig'
import { formulasOf, type Formula } from '../../pose/formulas'
import { LoadTimer } from '../../perf'

const SKIP_NODE_TYPES = new Set(['bone', 'camera', 'light'])

export async function loadDson(req: LoadRequest, ctx: LoadContext): Promise<RawLoad> {
  const library = req.library ?? req.source
  const file = req.rel.replace(/^\/+/, '')
  const timer = req.timer ?? new LoadTimer(file)
  const store = new DsonStore(library, timer)
  const doc = await store.load(file)
  timer.mark('read file')
  // camera, pose, material and render-settings presets: let the app apply or explain them
  const preset = describePreset(doc)
  if (preset) throw new PresetFileError(file, preset, doc)
  const warn = (msg: string) => ctx.warnings.push(msg)
  const progress = req.onProgress ?? (() => {})

  // ---- textures, shared across every surface
  const texLoader = new THREE.TextureLoader(ctx.manager)
  const texCache = new Map<string, THREE.Texture>()
  const tex: TextureGetter = (path, srgb) => {
    let rel = path
    try {
      rel = decodeURIComponent(path)
    } catch {
      /* already decoded */
    }
    rel = rel.replace(/\\/g, '/').replace(/^\/+/, '')
    const key = `${rel.toLowerCase()}|${srgb}`
    let t = texCache.get(key)
    if (!t) {
      const url = library.url(rel)
      // the manager supplies decoders for formats browsers can't read, like TIFF
      const loader = (ctx.manager.getHandler(url) as unknown as { load(url: string): THREE.Texture } | null) ?? texLoader
      t = loader.load(url)
      t.name = rel.split('/').pop() ?? rel
      t.colorSpace = srgb ? THREE.SRGBColorSpace : THREE.NoColorSpace
      // Genesis UVs use one 0..1 tile per surface group (UDIM-style); repeat maps each tile home
      t.wrapS = t.wrapT = THREE.RepeatWrapping
      t.anisotropy = 8
      texCache.set(key, t)
    }
    return t
  }

  const images = new Map<string, string>()
  collectImages(doc, images)

  const root = new THREE.Group()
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
  const skip = (node: Json, e: unknown) => {
    console.warn(e)
    // missing files are reported once, together, after every node has been tried
    if (!(e instanceof MissingFileError)) warn(`Skipped ${node.label ?? node.id}: ${(e as Error).message}`)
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
  }
  const jobs: MeshJob[] = []
  nodes.forEach((node, i) => {
    const d = defs[i]
    if ('error' in d) return skip(node, d.error)
    const { resolved } = d
    const def = resolved?.entry ?? {}
    const type = def.type ?? node.type
    if (SKIP_NODE_TYPES.has(type)) return

    const group = new THREE.Group()
    group.name = node.label ?? def.label ?? node.name ?? node.id
    const t = vec3Channel(node.translation ?? def.translation)
    const r = vec3Channel(node.rotation ?? def.rotation)
    const s = vec3Channel(node.scale ?? def.scale, [1, 1, 1])
    const gs = channelValue(node.general_scale ?? def.general_scale, 1)
    group.position.set(t[0], t[1], t[2])
    group.rotation.set(THREE.MathUtils.degToRad(r[0]), THREE.MathUtils.degToRad(r[1]), THREE.MathUtils.degToRad(r[2]), threeOrder(def.rotation_order ?? node.rotation_order ?? 'XYZ'))
    group.scale.set(s[0] * gs, s[1] * gs, s[2] * gs)

    const parentId = typeof node.parent === 'string' ? decodeURIComponent(node.parent.split('#').pop() ?? '') : ''
    ;(instanceGroups.get(parentId) ?? root).add(group)
    instanceGroups.set(node.id, group)
    if (!(node.geometries ?? []).length) return

    let rig: Rig | null = null
    if (resolved && type === 'figure') {
      rig = buildRig(resolved.doc.node_library ?? [], previewCenters.get(node.id))
      if (rig) {
        group.add(rig.root)
        rigs.push(rig)
      }
      figureFiles.push(resolved.file)
    }
    jobs.push({ node, group, type, rig, at: group.children.length })
  })

  // Meshes for every node at once, so UV-set and material files load while others build. They
  // are added in file order afterwards, which keeps the scene tree and morph targeting stable.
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
  jobs.forEach(({ group, at }, i) => {
    const out = results[i]
    if (!out.length) return
    group.add(...out.map((r) => r.mesh))
    group.children.splice(at, 0, ...group.children.splice(group.children.length - out.length))
    for (const r of out) {
      built++
      if (r.bones) skinned.push({ mesh: r.mesh as THREE.SkinnedMesh, bones: r.bones })
      if (r.figureMesh) meshes.push(r.figureMesh)
    }
  })
  timer.mark('build nodes')

  async function buildMeshes({ node, type, rig }: MeshJob) {
    const out: { mesh: THREE.Mesh; bones: THREE.Bone[] | null; figureMesh: FigureMesh | null }[] = []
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
      const shared = cacheable && !morphOwners.has(node.id) && !morphOwners.has(g.id)
      const cacheKey = `${geometryKey}|${uvUri ?? ''}`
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
          return timer.time('geometry', () => buildGeometry(geo, uvSet))
        })()
        // the cached one stays pristine: a morphed copy built first would hand on its edits
        if (cacheable) {
          const kept = shared ? build : build.then((m) => timer.time('geometry', () => copyDsonMesh(m)))
          kept.catch(() => {}) // a failed build is reported by this node; copies waiting on it report their own
          geometryCache.set(cacheKey, kept)
        }
        dm = await build
      }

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
            if (!m) materialCache.set(key, (m = buildMaterial(name, ch, tex)))
            return m
          })
        }),
      )

      // skin binding lives in the geometry's file, keyed to the geometry id
      const skinMod = rig
        ? ((gres.doc.modifier_library ?? []) as Json[]).find((m) => {
            if (!m.skin) return false
            const ref = parseRef(m.skin.geometry ?? '', gres.file)
            return !ref?.id || ref.id === geo.id
          })
        : undefined
      const bones = rig && skinMod ? timer.time('skin', () => applySkin(dm, skinMod.skin, rig)) : null

      const mesh = bones ? new THREE.SkinnedMesh(dm.geometry, materials) : new THREE.Mesh(dm.geometry, materials)
      mesh.name = geo.label ?? geo.name ?? g.id
      mesh.userData.recomputeNormals = dm.recomputeNormals
      // morphs only ever target unshared geometry
      out.push({ mesh, bones, figureMesh: shared ? null : { mesh, dson: dm, geometryKey, owners: [node.id, g.id] } })
    }
    return out
  }

  root.updateMatrixWorld(true)
  for (const { mesh, bones } of skinned) mesh.bind(new THREE.Skeleton(bones), mesh.matrixWorld)

  // ---- morphs
  const morphs = new MorphSet()
  // character presets set a controller dial; its formulas say which shape morphs it moves, and by how much
  if (applied.length) progress('Resolving character morphs')
  // resolved concurrently (each walks its own chain of files), summed in the original order
  const driven = await Promise.all(
    applied.map(async (m) => {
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
      for (const m of morphsFromDoc(mdoc, mfile, meshes, own.length ? own : undefined)) {
        const w = wanted.find((x) => x.id === m.id)
        if (!w) continue
        const prev = sliderValues.get(m.id)
        const name = prev === undefined || prev === w.value ? m.id : `${m.id} (${owner})`
        sliderValues.set(name, w.value)
        for (const part of m.parts) {
          const label = name === m.id ? part.label : `${part.label ?? m.id} (${owner})`
          morphs.addCpuTarget(name, part.mesh, part.target, { value: w.value, label, min: part.min, max: part.max, group: groupFromPath(mfile) })
        }
      }
    } catch (e) {
      if (!(e instanceof MissingFileError)) warn(`Morph file ${mfile.split('/').pop()}: ${(e as Error).message}`)
    }
  }
  timer.mark('scene morphs')

  // every other morph installed for the main figure, parsed on first use
  let morphFiles: string[] = []
  if (library instanceof FolderSource && figureFiles.length) {
    const base = figureFiles[0].split('/').slice(0, -1).join('/')
    try {
      progress('Indexing morphs')
      const perDir = await Promise.all(library.dirs.map((d) => findFiles(d, `${base}/Morphs`, ['.dsf'])))
      const found = [...new Set(perDir.flat())]
      morphFiles = found
      for (const f of found) {
        const stem = f.split('/').pop()!.replace(/\.dsf$/i, '')
        if (HIDDEN_MORPH.test(stem)) continue
        morphs.addLazy(stem, () => loadMorphFile(store, f, meshes), { group: groupFromPath(f) })
      }
    } catch {
      // no Morphs folder: fine
    }
  }
  morphs.flush()
  morphs.sort()
  timer.mark('index morphs')

  // posing for the main figure; other figures (conforming clothing) follow its bones by name
  let rig: PoseRig | undefined
  if (rigs.length) {
    // joint correctives: the figure's base corrective morphs and the "JCMs On" switch they read
    const correctiveFiles = morphFiles.filter((f) => /\/Base Correctives\//i.test(f) || /\/BaseJointCorrectives\.dsf$/i.test(f))
    const loadCorrectives = correctiveFiles.length
      ? async (): Promise<Correctives | null> => {
          const formulas: Formula[] = []
          const clamps = new Map<string, [number, number]>()
          const bases = new Map<string, number>()
          const ids = new Set<string>()
          for (const f of correctiveFiles) {
            let d: Json
            try {
              d = await store.load(f)
            } catch {
              continue
            }
            for (const mod of (d?.modifier_library ?? []) as Json[]) {
              formulas.push(...formulasOf(mod, f))
              const ch = mod.channel
              if (ch?.clamped) clamps.set(mod.id, [ch.min ?? 0, ch.max ?? 1])
              // switches such as "JCMs On" are bool channels
              const raw = ch?.current_value ?? ch?.value
              bases.set(mod.id, typeof raw === 'boolean' ? (raw ? 1 : 0) : channelValue(ch, 0))
            }
            for (const m of morphsFromDoc(d, f, meshes)) {
              for (const part of m.parts) morphs.addCpuTarget(m.id, part.mesh, part.target, { label: part.label, group: 'Joint correctives', hidden: true })
              ids.add(m.id)
            }
          }
          return { formulas, clamps, bases, morphs: ids, file: correctiveFiles[0] }
        }
      : undefined
    rig = new PoseRig(rigs[0], rigs.slice(1), morphs, loadCorrectives)
  }

  timer.mark('pose rig')

  const missing = [...store.missing]
  if (!built) throw new Error(missing.length ? missingMessage(root.name, missing) : 'No geometry could be built from this file.')
  if (missing.length) warn(missingMessage(root.name, missing))
  return { root, animations: [], morphs, rig, materialsFinal: true, unitsCm: true }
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
