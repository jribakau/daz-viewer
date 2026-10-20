// Viewport and camera settings shared by the Viewer, the settings file and the View tab.

export type DisplayMode = 'shaded' | 'clay' | 'wireframe' | 'normals'

export type ViewName = 'front' | 'back' | 'left' | 'right' | 'top' | 'bottom' | 'threeQuarter'

export interface ViewOptions {
  /** How the real-time view draws surfaces. Path tracing and RTX always render shaded. */
  display: DisplayMode
  grid: boolean
  /** Axis gizmo in the viewport corner (UI only). */
  gizmo: boolean
  /** Frame rate and triangle count overlay (UI only). */
  stats: boolean
  /** Box around the selected mesh. */
  selectionBox: boolean
  /** Render resolution as a multiple of CSS pixels; 0 = device pixels, capped at 2. */
  pixelRatio: number
  /** Stop drawing once the view has been still for a moment. */
  idle: boolean
}

export const defaultView: ViewOptions = {
  display: 'shaded',
  grid: false,
  gizmo: true,
  stats: true,
  selectionBox: true,
  pixelRatio: 0,
  idle: true,
}

export interface CameraOptions {
  /** Lens focal length in mm, with a 35 mm film gauge across the viewport's long edge (three's convention). */
  focalLength: number
  /** Depth of field in the path tracer and the RTX renderer. */
  dof: boolean
  fStop: number
  /** 'target' keeps the orbit target in focus; 'manual' uses `focusDistance`. */
  focusMode: 'target' | 'manual'
  /** Metres from the camera, for manual focus. */
  focusDistance: number
  /** 0 = round aperture, otherwise the blade count (path tracer only). */
  apertureBlades: number
  rotateSpeed: number
  zoomSpeed: number
  panSpeed: number
  damping: boolean
  zoomToCursor: boolean
  autoRotate: boolean
  /** Turntable speed in OrbitControls units: 2 = one turn every 30 s. */
  autoRotateSpeed: number
}

export const defaultCamera: CameraOptions = {
  focalLength: 40,
  dof: false,
  fStop: 2.8,
  focusMode: 'target',
  focusDistance: 3,
  apertureBlades: 0,
  rotateSpeed: 1,
  zoomSpeed: 1,
  panSpeed: 1,
  damping: true,
  zoomToCursor: false,
  autoRotate: false,
  autoRotateSpeed: 2,
}

export interface CameraBookmark {
  name: string
  position: [number, number, number]
  target: [number, number, number]
  focalLength: number
}

/** Camera direction from the target for each named view. Figures face +Z. */
export const VIEW_DIRECTIONS: Record<ViewName, [number, number, number]> = {
  front: [0, 0, 1],
  back: [0, 0, -1],
  right: [1, 0, 0],
  left: [-1, 0, 0],
  // a hair off the pole: looking straight down the up axis leaves the orbit undefined
  top: [0, 1, 1e-4],
  bottom: [0, -1, 1e-4],
  threeQuarter: [0.35, 0.18, 1],
}

/** Vertical field of view in degrees for a focal length, given the viewport aspect (w / h). */
export function fovForFocalLength(mm: number, aspect: number): number {
  // three's PerspectiveCamera.setFocalLength with filmGauge 35 mm fitted to the long edge
  const filmHeight = 35 / Math.max(aspect, 1)
  return (2 * Math.atan(filmHeight / 2 / mm) * 180) / Math.PI
}
