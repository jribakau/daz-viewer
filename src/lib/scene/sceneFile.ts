// The app's scene file (.fvscene): a JSON record of everything the viewer shows that it can put
// back by itself. The model and worn items are stored as where they came from, not as geometry;
// the rest is the state the panels edit: dial values, pose channels, node transforms and
// visibility, material edits, lighting, camera, render options and the render mode.
//
// Morph dials are stored whole (every non-zero dial), not as a diff: a character preset sets
// hundreds of dials at load, and whether the user moved one later makes no difference to what
// the figure looks like. Pose channels are stored where they differ from what loaded (the
// figure's own file may hold a pose), node transforms only for nodes the Scene tab touched.

import * as THREE from 'three/webgpu'
import type { LoadedModel } from '../loaders'
import type { LightingState } from '../viewer/Lighting'
import type { RasterOptions, RenderMode } from '../viewer/Viewer'
import type { CameraOptions, CameraBookmark } from '../viewer/view'
import type { PoseChannelKind } from '../pose/PoseRig'
import type { Settings } from '../ipc'
import type { AnimState } from '../anim/Animator'
import { editsToJson, type SurfaceEditsJson } from '../materials/edits'
import { surfaceOf } from '../materials/surface'
import { isSkin, readSkin, type SkinParams } from '../materials/skin'
import { initialOf } from '../state/transforms'

export const SCENE_EXTENSION = 'fvscene'
export const SCENE_VERSION = 1

export interface SceneNode {
  visible?: boolean
  p?: [number, number, number]
  /** Quaternion x, y, z, w. */
  q?: [number, number, number, number]
  s?: [number, number, number]
}

export interface SceneMaterial {
  edits?: SurfaceEditsJson
  /** Real-time skin shader parameters, for materials converted to skin. */
  sss?: SkinParams
}

export interface SceneCamera extends Omit<CameraBookmark, 'name'> {
  dof: boolean
  fStop: number
  focusMode: CameraOptions['focusMode']
  focusDistance: number
  apertureBlades: number
}

export interface SceneFile {
  version: typeof SCENE_VERSION
  /** Name of the app that wrote it, for a reader that finds the file by chance. */
  app: 'Figure Viewer'
  model: { path: string | null; rel: string; libraryRoot: string | null; format: string; name: string }
  subdivision: number
  /** Items put on from the content library (items in the figure's own file come with it). */
  worn: { rel: string; visible: boolean; label: string }[]
  morphs: Record<string, number>
  pose: { bone: string; kind: PoseChannelKind; axis: string; value: number }[]
  nodes: Record<string, SceneNode>
  materials: Record<string, SceneMaterial>
  lighting: LightingState & { hdri: string | null }
  raster: RasterOptions
  camera: SceneCamera
  render: { mode: RenderMode | 'rtx'; rtxSkinMode: Settings['rtxSkinMode'] }
  animation: { clip: string | null; time: number; speed: number; loop: boolean }
}

/** What the serializer reads; the viewer's state as the app holds it. */
export interface SceneSource {
  model: LoadedModel
  lighting: LightingState
  raster: RasterOptions
  settings: Settings
  mode: RenderMode | 'rtx'
  camera: Omit<CameraBookmark, 'name'>
  animation: AnimState
}

const round = (n: number, digits = 5) => +n.toFixed(digits)

// ------------------------------------------------------------------ node keys

/** A node's path under the model root: names, with `#n` for the n-th same-named sibling. */
export function nodeKey(o: THREE.Object3D, root: THREE.Object3D): string | null {
  const parts: string[] = []
  for (let n: THREE.Object3D | null = o; n && n !== root; n = n.parent) {
    if (!n.parent) return null // not under root
    const siblings = n.parent.children.filter((c) => c.name === n!.name)
    const i = siblings.indexOf(n)
    parts.unshift(encodeURIComponent(n.name) + (i > 0 ? `#${i}` : ''))
  }
  return parts.join('/')
}

export function findNode(root: THREE.Object3D, key: string): THREE.Object3D | null {
  let n: THREE.Object3D = root
  if (key === '') return root
  for (const part of key.split('/')) {
    const m = /^(.*?)(?:#(\d+))?$/.exec(part)!
    const name = decodeURIComponent(m[1])
    const i = m[2] ? +m[2] : 0
    const next = n.children.filter((c) => c.name === name)[i]
    if (!next) return null
    n = next
  }
  return n
}

// ------------------------------------------------------------------ writing

/** Material keys: the material's name, with `#n` for the n-th material of that name in mesh order. */
function materialKeys(root: THREE.Object3D): Map<THREE.Material, string> {
  const keys = new Map<THREE.Material, string>()
  const counts = new Map<string, number>()
  root.traverse((o) => {
    const mesh = o as THREE.Mesh
    if (!mesh.isMesh) return
    for (const m of Array.isArray(mesh.material) ? mesh.material : [mesh.material]) {
      if (keys.has(m)) continue
      const n = counts.get(m.name) ?? 0
      counts.set(m.name, n + 1)
      keys.set(m, n > 0 ? `${m.name}#${n}` : m.name)
    }
  })
  return keys
}

export function serializeScene(src: SceneSource): SceneFile {
  const { model, settings } = src
  const source = model.source ?? { path: null, rel: model.name, libraryRoot: null }

  const morphs: Record<string, number> = {}
  for (const ch of model.morphs.channels) if (!ch.hidden && ch.value !== 0) morphs[ch.name] = round(ch.value)

  const pose: SceneFile['pose'] = []
  for (const pb of model.rig?.bones ?? [])
    for (const a of pb.axes) if (a.value !== a.initial) pose.push({ bone: pb.id, kind: a.kind, axis: a.axis, value: round(a.value) })

  const nodes: Record<string, SceneNode> = {}
  model.root.traverse((o) => {
    if (o === model.root || (o as THREE.Bone).isBone || o.userData.outlineHull) return
    const i = initialOf(o)
    if (!i) return
    const node: SceneNode = {}
    if (o.visible !== i.visible) node.visible = o.visible
    if (!i.p.equals(o.position)) node.p = o.position.toArray().map((n) => round(n)) as SceneNode['p']
    if (!i.q.equals(o.quaternion)) node.q = o.quaternion.toArray().map((n) => round(n, 6)) as SceneNode['q']
    if (!i.s.equals(o.scale)) node.s = o.scale.toArray().map((n) => round(n)) as SceneNode['s']
    if (Object.keys(node).length) {
      const key = nodeKey(o, model.root)
      if (key !== null) nodes[key] = node
    }
  })

  const materials: Record<string, SceneMaterial> = {}
  for (const [m, key] of materialKeys(model.root)) {
    const entry: SceneMaterial = {}
    const edits = surfaceOf(m)?.edits
    if (edits && Object.keys(edits).length) entry.edits = editsToJson(edits)
    if (isSkin(m)) entry.sss = readSkin(m)
    if (Object.keys(entry).length) materials[key] = entry
  }

  const worn = (model.wardrobe?.items ?? []).filter((i) => i.rel !== null).map((i) => ({ rel: i.rel!, visible: i.visible, label: i.label }))

  const c = settings.camera
  const anim = src.animation
  return {
    version: SCENE_VERSION,
    app: 'Figure Viewer',
    model: { ...source, format: model.format, name: model.name },
    subdivision: settings.subdivision,
    worn,
    morphs,
    pose,
    nodes,
    materials,
    lighting: { ...src.lighting, hdri: settings.hdri },
    raster: { ...src.raster },
    camera: {
      position: src.camera.position.map((n) => round(n)) as [number, number, number],
      target: src.camera.target.map((n) => round(n)) as [number, number, number],
      focalLength: src.camera.focalLength,
      dof: c.dof,
      fStop: c.fStop,
      focusMode: c.focusMode,
      focusDistance: c.focusDistance,
      apertureBlades: c.apertureBlades,
    },
    render: { mode: src.mode, rtxSkinMode: settings.rtxSkinMode },
    animation: { clip: anim.clips[anim.current]?.name ?? null, time: round(anim.time, 4), speed: anim.speed, loop: anim.loop },
  }
}

// ------------------------------------------------------------------ reading

const isObj = (v: unknown): v is Record<string, unknown> => !!v && typeof v === 'object' && !Array.isArray(v)

/** Parses a scene file's text; throws with a readable message when it isn't one this version reads. */
export function parseScene(text: string): SceneFile {
  let doc: unknown
  try {
    doc = JSON.parse(text)
  } catch {
    throw new Error('not a JSON file')
  }
  if (!isObj(doc) || !isObj(doc.model) || typeof doc.model.rel !== 'string') throw new Error('not a Figure Viewer scene file')
  if (doc.version !== SCENE_VERSION) throw new Error(`scene file version ${String(doc.version)} is not supported (this build reads version ${SCENE_VERSION})`)
  const s = doc as unknown as SceneFile
  // older or hand-edited files: every section is optional, and absent sections apply nothing
  s.worn = Array.isArray(s.worn) ? s.worn : []
  s.morphs = isObj(s.morphs) ? s.morphs : {}
  s.pose = Array.isArray(s.pose) ? s.pose : []
  s.nodes = isObj(s.nodes) ? s.nodes : {}
  s.materials = isObj(s.materials) ? s.materials : {}
  return s
}
