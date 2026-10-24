// The app's scene file (.fvscene): a JSON record of everything the viewer shows that it can put
// back by itself. The model and worn items are stored as where they came from, not as geometry;
// the rest is the state the panels edit: dial values, pose channels, material edits, lighting,
// camera, render options and the render mode. native/scene.ts writes and applies it.
//
// Morph dials are stored whole (every non-zero dial), not as a diff: a character preset sets
// hundreds of dials at load, and whether the user moved one later makes no difference to what
// the figure looks like. Pose channels are stored where they differ from what loaded.
//
// Files written by the TypeScript viewer before the cutover have the same shape; their `nodes`
// (Scene tab transforms) and real-time skin parameters are read and ignored.

import type { LightingState, RasterOptions, RenderMode, CameraOptions, CameraBookmark } from '../options'
import type { Settings } from '../ipc'

export const SCENE_EXTENSION = 'fvscene'
export const SCENE_VERSION = 1

export type PoseChannelKind = 'rotation' | 'translation' | 'scale'

export interface SceneNode {
  visible?: boolean
  p?: [number, number, number]
  /** Quaternion x, y, z, w. */
  q?: [number, number, number, number]
  s?: [number, number, number]
}

export interface SceneMaterial {
  /** The Material panel's edits, as `material.set` takes them. */
  edits?: Record<string, unknown>
}

export interface SceneCamera extends Omit<CameraBookmark, 'name'> {
  dof: boolean
  fStop: number
  focusMode: CameraOptions['focusMode']
  focusDistance: number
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
  /** Material presets opened onto the figure from the library, in order; applied before `materials`. */
  materialPresets?: string[]
  /** Whether dForce drapes the dynamic garments; absent leaves the renderer's default. */
  dforce?: boolean
  lighting: LightingState & { hdri: string | null }
  raster: RasterOptions
  camera: SceneCamera
  /** `pathtrace` in files from the TypeScript viewer, read as Real-time. */
  render: { mode: RenderMode | 'pathtrace'; rtxSkinMode: Settings['rtxSkinMode'] }
  animation: { clip: string | null; time: number; speed: number; loop: boolean }
}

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
  s.materialPresets = Array.isArray(s.materialPresets) ? s.materialPresets.filter((p) => typeof p === 'string') : []
  if (typeof s.dforce !== 'boolean') delete s.dforce
  return s
}
