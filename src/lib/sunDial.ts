// The sun dial: the sun's direction drawn from above, as a plan of the scene. The horizon is the
// rim, the zenith the centre; the figure's front (+Z, azimuth 0) is at the bottom and +X to the
// right, as the front view has them, so the camera's place on the rim reads as the picture does.
// Pure geometry for SunDial.svelte; the azimuth is the renderer's (fv_lighting.cpp sunDirection).

import type { LightingState } from './options'
import { TIME_STOPS, dayRange, stopHour, sunAt } from './sunPath'

/** The lowest the dial takes the sun: the Elevation slider's. */
export const DIAL_MIN_ELEVATION = -10

const rad = (d: number) => (d * Math.PI) / 180
const deg = (r: number) => (r * 180) / Math.PI

/** Degrees into −180…180. */
export function wrapAzimuth(a: number): number {
  const w = ((((a + 180) % 360) + 360) % 360) - 180
  return w === -180 && a > 0 ? 180 : w
}

/** A direction's place on a dial whose horizon has radius 1: x to the right, y down. */
export function dialPoint(azimuth: number, elevation: number): { x: number; y: number } {
  const r = (90 - elevation) / 90
  return { x: r * Math.sin(rad(azimuth)), y: r * Math.cos(rad(azimuth)) }
}

/** A place on the dial back to a direction, the elevation held to the dial's range; at the very centre the azimuth stays `keep`. */
export function dialAngles(x: number, y: number, keep = 0): { azimuth: number; elevation: number } {
  const r = Math.hypot(x, y)
  const elevation = Math.min(90, Math.max(DIAL_MIN_ELEVATION, 90 - 90 * r))
  return { azimuth: r < 1e-6 ? keep : deg(Math.atan2(x, y)), elevation }
}

/** Where a camera looks from around its target, as an azimuth; null for none, or one looking straight down or up. */
export function viewAzimuth(position?: readonly number[], target?: readonly number[]): number | null {
  if (!position || !target || position.length < 3 || target.length < 3) return null
  const dx = position[0] - target[0]
  const dz = position[2] - target[2]
  if (Math.hypot(dx, dz) < 1e-6) return null
  return deg(Math.atan2(dx, dz))
}

type SunClock = Pick<LightingState, 'sunAzimuth' | 'sunTime' | 'sunSeason'>

/**
 * The physical sky's day as the dial draws it: the sun's path through the season, turned to the
 * heading the panel's azimuth gives it (sunPatch), twilight to twilight; null while the sun has no
 * time (placed by hand higher than the season takes it, or under the twilight).
 */
export function dayArc(L: SunClock, steps = 48): { azimuth: number; elevation: number }[] | null {
  if (L.sunTime === null) return null
  const [first, last] = dayRange(L.sunSeason)
  const from = sunAt(L.sunTime, L.sunSeason).swing
  return Array.from({ length: steps + 1 }, (_, i) => {
    const s = sunAt(first + ((last - first) * i) / steps, L.sunSeason)
    return { azimuth: wrapAzimuth(L.sunAzimuth + s.swing - from), elevation: s.elevation }
  })
}

/** The time stops on that path, where the dial marks them: those of the night are off it. */
export function dayStops(L: SunClock) {
  if (L.sunTime === null) return []
  const from = sunAt(L.sunTime, L.sunSeason).swing
  return TIME_STOPS.map((stop) => {
    const hour = stopHour(stop, L.sunSeason)
    const s = sunAt(hour, L.sunSeason)
    return { stop, hour, azimuth: wrapAzimuth(L.sunAzimuth + s.swing - from), elevation: s.elevation }
  }).filter((s) => s.elevation >= DIAL_MIN_ELEVATION)
}

/**
 * Where the light comes from as the picture has it, in a photographer's words: front, three-quarter,
 * side, rim or back light, from the camera's left or right, and how high. `view`, the camera's
 * azimuth (viewAzimuth); without one, the figure's front stands in for it.
 */
export function lightFromView(azimuth: number, elevation: number, view: number | null): string {
  const rel = wrapAzimuth(azimuth - (view ?? 0))
  const off = Math.abs(rel)
  const side = rel > 0 ? 'right' : 'left'
  const height = elevation < 0 ? `${Math.round(-elevation)}° under the horizon` : `${Math.round(elevation)}° up`
  if (elevation >= 80) return `Overhead, ${height}`
  const from = view === null ? "the figure's" : "the camera's"
  if (off <= 20) return `Front light, ${height}`
  if (off >= 160) return `Back light, ${height}`
  const kind = off < 65 ? 'Three-quarter light' : off <= 115 ? 'Side light' : 'Rim light'
  return `${kind} from ${from} ${side}, ${height}`
}
