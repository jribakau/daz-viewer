// What the panels set and the settings file keeps: the Light tab, the Render tab's real-time
// options, the View tab's display and lens. The renderer takes them through `lighting.set`,
// `view.set` and `camera.set` (native/lighting.ts, state/native.svelte.ts).
import { defaultFrame, type FrameOptions } from './frame'


export type BackgroundMode = 'environment' | 'blurred' | 'color'
/** Where the environment comes from: the built-in studio, an HDRI, the physical sky, a plain colour or none. */
export type EnvSource = 'studio' | 'hdr' | 'sky' | 'plain' | 'none'

export interface LightingState {
  envSource: EnvSource
  envName: string
  /** The plain-colour environment. */
  plainColor: string
  envIntensity: number
  envRotation: number // degrees
  background: BackgroundMode
  backgroundColor: string
  backgroundBlur: number
  sunEnabled: boolean
  sunIntensity: number
  sunAzimuth: number // degrees
  sunElevation: number // degrees
  sunColor: string
  sunShadowSoftness: number
}

export const defaultLighting: LightingState = {
  envSource: 'studio',
  envName: 'Studio (built-in)',
  plainColor: '#808080',
  envIntensity: 1,
  envRotation: 0,
  background: 'blurred',
  backgroundColor: '#2a2d33',
  backgroundBlur: 0.35,
  sunEnabled: true,
  sunIntensity: 2.2,
  sunAzimuth: 35,
  sunElevation: 50,
  sunColor: '#fff4e6',
  sunShadowSoftness: 3,
}

/** The renderer's two views: its rasterizer (Real-time) and its path tracer (RTX). */
export type RenderMode = 'raster' | 'rtx'
export type ToneMap = 'aces' | 'agx' | 'neutral' | 'filmic'

export interface RasterOptions {
  shadows: boolean
  /** Under the figures: a lit floor, a shadow catcher over the background, or none. */
  ground: 'floor' | 'catcher' | 'off'
  /** The sun's shadow map, in texels. */
  shadowSize: number
  /** Shadow penumbrae widen away from the occluder. */
  contactHardening: boolean
  toneMap: ToneMap
  exposure: number
}

export const defaultRaster: RasterOptions = {
  shadows: true,
  ground: 'floor',
  shadowSize: 4096,
  contactHardening: true,
  // hue-preserving: ACES's per-channel curve turns bright skin salmon as red clips first
  toneMap: 'neutral',
  exposure: 1,
}

export type DisplayMode = 'shaded' | 'clay' | 'wireframe' | 'normals'

export type ViewName = 'front' | 'back' | 'left' | 'right' | 'top' | 'bottom' | 'threeQuarter'

export interface ViewOptions {
  /** How the real-time view draws surfaces. RTX always renders shaded. */
  display: DisplayMode
  grid: boolean
  /** Axis gizmo in the viewport corner (UI only). */
  gizmo: boolean
  /** Line markers for the props without a mesh: camera frustums, lights. */
  helpers: boolean
  /** A click in the viewport selects what it hits; off, it leaves the selection as it is. */
  select: boolean
  /** Frame rate, CPU and GPU time, input latency and GPU memory over the viewport (UI only). */
  stats: boolean
  /** Those stats' table of CPU and GPU time per renderer function (UI only). */
  statsFunctions: boolean
  /** The aspect ratio the view is composed for, and how the viewport shows it (lib/frame.ts). */
  frame: FrameOptions
}

export const defaultView: ViewOptions = {
  display: 'shaded',
  grid: false,
  gizmo: true,
  helpers: true,
  select: true,
  stats: false,
  statsFunctions: false,
  frame: { ...defaultFrame },
}

export interface CameraOptions {
  /** Lens focal length in mm, with a 35 mm film gauge across the viewport's long edge. */
  focalLength: number
  /** Depth of field in RTX. */
  dof: boolean
  fStop: number
  /** 'target' keeps the orbit target in focus; 'manual' uses `focusDistance`. */
  focusMode: 'target' | 'manual'
  /** Metres from the camera, for manual focus. */
  focusDistance: number
  /** Aperture blades: 0 a round aperture, else 3 to 16 straight blades (the bokeh's shape in RTX). */
  blades: number
  /** Degrees, the first blade's corner from the camera's right toward its up. */
  bladeRotation: number
}

export const defaultCamera: CameraOptions = {
  focalLength: 40,
  dof: false,
  fStop: 2.8,
  focusMode: 'target',
  focusDistance: 3,
  blades: 0,
  bladeRotation: 0,
}

type Vec3 = readonly [number, number, number]

/**
 * A camera's orientation as an [x, y, z, w] quaternion, from where it is, what it looks at and its
 * up (a camera looks down its -Z).
 */
export function quatFromLookAt(position: Vec3, target: Vec3, up: Vec3): [number, number, number, number] {
  const sub = (a: Vec3, b: Vec3): [number, number, number] => [a[0] - b[0], a[1] - b[1], a[2] - b[2]]
  const cross = (a: Vec3, b: Vec3): [number, number, number] => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
  const len = (a: Vec3) => Math.hypot(a[0], a[1], a[2])
  const norm = (a: Vec3): [number, number, number] => {
    const l = len(a)
    return l === 0 ? [0, 0, 0] : [a[0] / l, a[1] / l, a[2] / l]
  }
  let z = sub(position, target)
  // eye and target in one place: look down -Z
  if (len(z) === 0) z = [z[0], z[1], 1]
  z = norm(z)
  let x = cross(up, z)
  // up parallel to the view: nudge the view off it
  if (len(x) === 0) {
    if (Math.abs(up[2]) === 1) z = [z[0] + 0.0001, z[1], z[2]]
    else z = [z[0], z[1], z[2] + 0.0001]
    z = norm(z)
    x = cross(up, z)
  }
  x = norm(x)
  const y = cross(z, x)
  const [m11, m12, m13] = [x[0], y[0], z[0]]
  const [m21, m22, m23] = [x[1], y[1], z[1]]
  const [m31, m32, m33] = [x[2], y[2], z[2]]
  const trace = m11 + m22 + m33
  if (trace > 0) {
    const s = 0.5 / Math.sqrt(trace + 1)
    return [(m32 - m23) * s, (m13 - m31) * s, (m21 - m12) * s, 0.25 / s]
  }
  if (m11 > m22 && m11 > m33) {
    const s = 2 * Math.sqrt(1 + m11 - m22 - m33)
    return [0.25 * s, (m12 + m21) / s, (m13 + m31) / s, (m32 - m23) / s]
  }
  if (m22 > m33) {
    const s = 2 * Math.sqrt(1 + m22 - m11 - m33)
    return [(m12 + m21) / s, 0.25 * s, (m23 + m32) / s, (m13 - m31) / s]
  }
  const s = 2 * Math.sqrt(1 + m33 - m11 - m22)
  return [(m13 + m31) / s, (m23 + m32) / s, 0.25 * s, (m21 - m12) / s]
}

/** Vertical field of view in degrees for a focal length, given the viewport aspect (w / h). */
export function fovForFocalLength(mm: number, aspect: number): number {
  // a 35 mm film gauge fitted to the long edge
  const filmHeight = 35 / Math.max(aspect, 1)
  return (2 * Math.atan(filmHeight / 2 / mm) * 180) / Math.PI
}
