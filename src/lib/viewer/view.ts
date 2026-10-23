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

type Vec3 = readonly [number, number, number]

/**
 * A camera's orientation as an [x, y, z, w] quaternion, from where it is, what it looks at and its
 * up: three's Matrix4.lookAt (a camera looks down its -Z) and Quaternion.setFromRotationMatrix.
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
  // three's PerspectiveCamera.setFocalLength with filmGauge 35 mm fitted to the long edge
  const filmHeight = 35 / Math.max(aspect, 1)
  return (2 * Math.atan(filmHeight / 2 / mm) * 180) / Math.PI
}
