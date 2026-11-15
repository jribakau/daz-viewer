// The physical sky's sun by the clock: where it stands at a time of day in a season, at a mid
// latitude, and the exposure that keeps a figure readable as it goes down. The sun's two angles stay
// all the renderer knows; the time is the app's, kept true to the elevation (followElevation).
//
// The arc turns with the Azimuth slider: the time says how high the sun is and how far along its
// arc, the azimuth where around the figure that puts it. Sun time: noon is when it is highest.

import type { BackdropBody, LightingState, Season } from './options'
import { hexToRgb } from './color'

export type DaySide = 'morning' | 'afternoon'

export const SEASONS: { value: Season; label: string }[] = [
  { value: 'summer', label: 'Summer' },
  { value: 'equinox', label: 'Spring / autumn' },
  { value: 'winter', label: 'Winter' },
]

/** Degrees north: a mid latitude, where noon stands at 68° in summer and 22° in winter. */
export const LATITUDE = 45
/**
 * Where the clock's place is, degrees north: LATITUDE, or while a planet stands the place on it where
 * the figures do (the backdrop topic's `latitude`), which may be south of its equator. The sun's and
 * the moon's arcs and the night sky's turn are for that place.
 */
let latitude = LATITUDE
export function setLatitude(degrees: number | null) {
  latitude = degrees ?? LATITUDE
}
export const latitudeNow = () => latitude

/**
 * The other bodies in a planet's sky while one stands (the backdrop topic's `bodies`), whose light the
 * meter counts (bodiesLight); none otherwise. Set from the topic, as the latitude is.
 */
let skyBodies: readonly BackdropBody[] = []
export function setSkyBodies(bodies: readonly BackdropBody[] | null) {
  skyBodies = bodies ?? []
}
export const skyBodiesNow = () => skyBodies
const DECLINATION: Record<Season, number> = { summer: 23.44, equinox: 0, winter: -23.44 }

/** Civil twilight's end, past which the sky is all but dark: where the dial's day arc and the day's stops end. */
export const TWILIGHT = -6

/** The clock's range: the whole day, its night too, when the moon may be the sky's light. */
export const CLOCK_RANGE: [number, number] = [0, 24]

const rad = (d: number) => (d * Math.PI) / 180
const deg = (r: number) => (r * 180) / Math.PI

/**
 * The sun at a sun-time hour (12 is noon): its elevation, and `swing`, its azimuth from where it
 * stands at noon, positive in the afternoon. Degrees.
 */
export function sunAt(hour: number, season: Season): { elevation: number; swing: number } {
  const h = rad(15 * (hour - 12))
  const phi = rad(latitude)
  const delta = rad(DECLINATION[season])
  const elevation = deg(Math.asin(Math.sin(phi) * Math.sin(delta) + Math.cos(phi) * Math.cos(delta) * Math.cos(h)))
  const swing = deg(Math.atan2(Math.sin(h), Math.cos(h) * Math.sin(phi) - Math.tan(delta) * Math.cos(phi)))
  return { elevation, swing }
}

/** The hour the sun stands at an elevation, before noon or after; null when it never does in that season. */
export function hourAt(elevation: number, season: Season, side: DaySide): number | null {
  const phi = rad(latitude)
  const delta = rad(DECLINATION[season])
  const cosH = (Math.sin(rad(elevation)) - Math.sin(phi) * Math.sin(delta)) / (Math.cos(phi) * Math.cos(delta))
  if (cosH > 1 || cosH < -1) return null
  const h = deg(Math.acos(cosH)) / 15
  return side === 'morning' ? 12 - h : 12 + h
}

/** The clock's range in a season: from the blue hour before sunrise to the one after sunset. */
export function dayRange(season: Season): [number, number] {
  return [hourAt(TWILIGHT, season, 'morning')!, hourAt(TWILIGHT, season, 'afternoon')!]
}

export interface TimeStop {
  id: string
  label: string
  title: string
  /** A clock hour, or the sun's elevation on one side of the day. */
  at: number | { elevation: number; side: DaySide }
}

export const TIME_STOPS: TimeStop[] = [
  { id: 'dawn', label: 'Dawn', title: 'First light: the sun 2° under the horizon, the sky alone lights the figure', at: { elevation: -2, side: 'morning' } },
  { id: 'morning', label: 'Morning', title: '9 in the morning', at: 9 },
  { id: 'noon', label: 'Noon', title: 'The sun at its highest', at: 12 },
  { id: 'afternoon', label: 'Afternoon', title: '3 in the afternoon', at: 15 },
  { id: 'golden', label: 'Golden hour', title: 'The sun 6° up in the evening: warm, low and long-shadowed', at: { elevation: 6, side: 'afternoon' } },
  { id: 'sunset', label: 'Sunset', title: 'The sun 1° up, about to go: red, raking light', at: { elevation: 1, side: 'afternoon' } },
  { id: 'blue', label: 'Blue hour', title: 'The sun 4° under the horizon: a cool, even sky light and no shadows', at: { elevation: -4, side: 'afternoon' } },
  { id: 'night', label: 'Night', title: "Midnight: the moon lights the scene when it is up (its phase under Moon)", at: 24 },
]

/** A stop's hour in a season. */
export function stopHour(stop: TimeStop, season: Season): number {
  if (typeof stop.at === 'number') return stop.at
  return hourAt(stop.at.elevation, season, stop.at.side)!
}

/** Sun time as a clock reads it: 17:05, midnight 0:00. */
export function clock(hour: number): string {
  const minutes = Math.round(hour * 60) % (24 * 60)
  return `${Math.floor(minutes / 60)}:${String(minutes % 60).padStart(2, '0')}`
}

/** A typed time back to hours: 17:30, 17 or 17.5; NaN when it is none of those. */
export function parseClock(text: string): number {
  const m = /^(\d{1,2}):(\d{1,2})$/.exec(text.trim())
  if (m) return Number(m[2]) < 60 ? Number(m[1]) + Number(m[2]) / 60 : NaN
  return text.trim() === '' ? NaN : Number(text)
}

const wrap = (d: number) => ((((d + 180) % 360) + 360) % 360) - 180

type SunState = Pick<LightingState, 'sunAzimuth' | 'sunElevation' | 'sunTime' | 'sunSeason'>

/**
 * The sun at a time (and season), as a patch of the panel: the new height, and the azimuth turned
 * by the arc's swing between the two times, so the arc keeps its place around the figure. From a
 * sun placed by hand (no time) the azimuth stays and the sun only rises or sinks to the time's height.
 */
export function sunPatch(L: SunState, hour: number, season: Season = L.sunSeason): Pick<LightingState, 'sunAzimuth' | 'sunElevation' | 'sunTime' | 'sunSeason'> {
  const time = Math.min(CLOCK_RANGE[1], Math.max(CLOCK_RANGE[0], hour))
  const to = sunAt(time, season)
  const from = L.sunTime === null ? to.swing : sunAt(L.sunTime, L.sunSeason).swing
  return { sunTime: time, sunSeason: season, sunElevation: to.elevation, sunAzimuth: wrap(L.sunAzimuth + to.swing - from) }
}

/**
 * The time to keep once the elevation may have moved (a drag of Elevation, an undo, a scene file):
 * the same while it matches, else the hour that height comes at on the same side of noon (the
 * afternoon for a sun that had no time), else none: the sun is higher, or lower, than it gets in
 * that season.
 */
export function followElevation(L: SunState): number | null {
  if (L.sunTime !== null && Math.abs(sunAt(L.sunTime, L.sunSeason).elevation - L.sunElevation) < 1e-3) return L.sunTime
  return hourAt(L.sunElevation, L.sunSeason, L.sunTime !== null && L.sunTime < 12 ? 'morning' : 'afternoon')
}

// The light the physical sky and its sun (at the panel's default strength, 2.2) put on a white
// diffuse ball standing on the floor (20% grey, as the sky's own ground), by the sun's elevation:
// the mean of the ball lit from the camera's side and from behind, path-traced, which stands in for
// the light reaching a figure from all round. Measured 2026-11-02 on the renderer's Earth
// atmosphere. The built-in studio, on the same floor, gives 0.615 the same way.
// (On a flat card facing up, the same sky's daylight falls with the sun's height as published
// clear-sky daylight does: within 8% down to 6°, the sky's share of it a little under, most so at
// a low sun.)
// Past -8 the measured slope (a decade every two degrees) is carried on to astronomical night, where
// it stops: the night without a moon is the moon's to light.
const SKY_LIGHT: [number, number][] = [
  [-18, 1.2e-10], [-15, 4e-9], [-12, 1.3e-7], [-10, 1.4e-6],
  [-8, 1.404e-5], [-6, 1.486e-4], [-4, 9.98e-4], [-2, 5.145e-3], [-1, 1.007e-2], [0, 1.866e-2], [1, 3.891e-2], [2, 8.04e-2],
  [4, 0.2001], [6, 0.3242], [10, 0.5197], [15, 0.6642], [20, 0.7406], [30, 0.7963], [45, 0.7814], [60, 0.7331], [75, 0.6836], [90, 0.6631],
]
// The sky alone, its sun off (Open shade): the same ball, on a floor in the shade too. Under the
// horizon the sun gives nothing, so the two are one there.
const SHADE_LIGHT: [number, number][] = [
  ...SKY_LIGHT.filter(([e]) => e < 0),
  [0, 1.85e-2], [1, 3.204e-2], [2, 5.083e-2], [4, 9.521e-2], [6, 0.1366], [10, 0.1929], [15, 0.2232], [20, 0.2315], [30, 0.2293],
  [45, 0.2221], [60, 0.2225], [75, 0.2187], [90, 0.2171],
]
const STUDIO_LIGHT = 0.615
// the light falls about exponentially as the sun sets: straight lines between its logarithms
const logs = (table: [number, number][]) => table.map(([e, v]): [number, number] => [e, Math.log(v)])
const SKY_LOG = logs(SKY_LIGHT)
const SHADE_LOG = logs(SHADE_LIGHT)

// How much darker than the studio the picture is let to get, in stops: three at night, two at the end
// of twilight, half a stop at sunset, none by day, so dusk and night still read as they are.
const DIMMING: [number, number][] = [[-18, 3], [-6, 2], [0, 0.5], [10, 0]]

/** A table's value at x, its points in rising x: straight between them, its ends beyond them. */
function along(table: [number, number][], x: number): number {
  if (x <= table[0][0]) return table[0][1]
  for (let i = 1; i < table.length; i++) {
    const [x1, y1] = table[i]
    if (x <= x1) {
      const [x0, y0] = table[i - 1]
      return y0 + ((y1 - y0) * (x - x0)) / (x1 - x0)
    }
  }
  return table[table.length - 1][1]
}

/**
 * The physical sky's light on a figure at a sun elevation, against the built-in studio's (1: the
 * same); `sunOn` false, the sky's alone, as in a shade.
 */
export function skyLight(elevation: number, sunOn = true): number {
  return Math.exp(along(sunOn ? SKY_LOG : SHADE_LOG, elevation)) / STUDIO_LIGHT
}

// The sky behind a figure lit from straight behind, as a camera in front of it at eye level sees it:
// the median of the sky half of the frame, at exposure 1, the sun's glow around the figure. The same
// ball and floor, 2026-11-02. It is brightest with the sun 10-20 degrees up behind, and at dusk
// 5-12 times the light on the side of the figure the camera sees, which is why a sunset metered for the
// figure washes its sky out. The glow is close round the sun: with the sun behind the camera instead,
// the sky behind the figure stays under 1 at any height and is left to the figure's meter.
const BACKLIT_SKY: [number, number][] = [
  [-6, 1.187e-3], [-4, 5.913e-3], [-2, 2.337e-2], [-1, 4.624e-2], [0, 9.707e-2], [1, 0.1944], [2, 0.3359], [4, 0.6954],
  [6, 1.08], [10, 1.715], [15, 1.981], [20, 1.785], [30, 1.148], [45, 0.6028], [68.4, 0.403],
]
const BACKLIT_LOG = logs(BACKLIT_SKY)
/**
 * The brightest the sky behind the figure is let to get, at exposure 1: past it the tone curve
 * washes a sunset's orange out to pink and white.
 */
const SKY_CEILING = 0.5

// ---- the moon ---------------------------------------------------------------------------------------
//
// Where it stands follows from the sun's clock: it travels the sun's path through the year (the
// ecliptic, its own 5° tilt to it left out), as far east of the sun as its phase says, 0 new to 0.5
// full and back. Its light against the sun's falls with the phase as measured (src/moon.hpp).

const OBLIQUITY = 23.44
/** The sun's place on its yearly path in a season, degrees: the summer solstice, the spring equinox, the winter solstice. */
const SUN_LONGITUDE: Record<Season, number> = { summer: 90, equinox: 0, winter: 270 }

/** A place on the sun's yearly path, degrees along it, as right ascension and declination, degrees. */
function equatorial(longitude: number): { ra: number; dec: number } {
  const l = rad(longitude)
  const e = rad(OBLIQUITY)
  return { ra: deg(Math.atan2(Math.sin(l) * Math.cos(e), Math.cos(l))), dec: deg(Math.asin(Math.sin(e) * Math.sin(l))) }
}

/**
 * The moon at a sun-time hour, in a season, at a phase: its elevation, and its `swing` as the sun's
 * (sunAt). A full moon rises at sunset and stands highest at midnight; a first quarter is highest at
 * sunset; a new moon goes with the sun.
 */
export function moonAt(hour: number, season: Season, phase: number): { elevation: number; swing: number } {
  const sun = equatorial(SUN_LONGITUDE[season])
  const moon = equatorial(SUN_LONGITUDE[season] + 360 * phase)
  // the moon's hour angle: the sun's, less how far east of the sun it stands
  const h = rad(15 * (hour - 12) - (moon.ra - sun.ra))
  const phi = rad(latitude)
  const delta = rad(moon.dec)
  const elevation = deg(Math.asin(Math.sin(phi) * Math.sin(delta) + Math.cos(phi) * Math.cos(delta) * Math.cos(h)))
  const swing = deg(Math.atan2(Math.sin(h), Math.cos(h) * Math.sin(phi) - Math.tan(delta) * Math.cos(phi)))
  return { elevation, swing }
}

/** The full moon's light against the sun's, above the air (src/moon.hpp kFullShare). */
const MOON_FULL_SHARE = 2.5e-6

/** The moon's light against the sun's at a phase angle, degrees, 0 full to 180 new (src/moon.hpp lightShare). */
export function moonLightShare(phaseAngle: number): number {
  const a = Math.min(180, Math.abs(phaseAngle))
  return a >= 179 ? 0 : MOON_FULL_SHARE * 10 ** (-0.4 * (0.026 * a + 4e-9 * a ** 4))
}

/** The phases the panel names, by the share of the cycle. */
export const MOON_PHASES: { value: number; label: string }[] = [
  { value: 0, label: 'New' },
  { value: 0.25, label: 'First quarter' },
  { value: 0.5, label: 'Full' },
  { value: 0.75, label: 'Last quarter' },
]

/** A phase's name: new, waxing crescent, first quarter, waxing gibbous, full and so on round. */
export function moonPhaseName(phase: number): string {
  const names = ['New', 'Waxing crescent', 'First quarter', 'Waxing gibbous', 'Full', 'Waning gibbous', 'Last quarter', 'Waning crescent']
  return names[Math.round((((phase % 1) + 1) % 1) * 8) % 8]
}

type MoonState = Pick<LightingState, 'envSource' | 'sunAzimuth' | 'sunElevation' | 'sunSeason'> &
  Partial<Pick<LightingState, 'sunTime' | 'moonEnabled' | 'moonPhase'>>

export interface MoonPlace {
  azimuth: number
  elevation: number
  /** The angle at the moon between the sun and the Earth, degrees: 0 full, 180 new. */
  phaseAngle: number
  /** Its light against the sun's. */
  share: number
  /** Whether it is the sky's light: up, and its light beats what is left of the twilight. */
  light: boolean
}

const unit = (azimuth: number, elevation: number) => {
  const a = rad(azimuth)
  const e = rad(elevation)
  return [Math.cos(e) * Math.sin(a), Math.sin(e), Math.cos(e) * Math.cos(a)]
}

/**
 * The clock's hour for a lighting: its time, or for a sun placed by hand the hour its height comes at
 * in the afternoon, or midnight under the horizon past where the season takes it.
 */
export function clockHour(L: Pick<LightingState, 'sunElevation' | 'sunSeason'> & Partial<Pick<LightingState, 'sunTime'>>): number {
  return L.sunTime ?? hourAt(L.sunElevation, L.sunSeason, 'afternoon') ?? (L.sunElevation < 0 ? 24 : 12)
}

/**
 * The sky's turn by the clock, as the renderer's night takes it (protocol 72): the sidereal time, the
 * right ascension on the meridian, degrees (the sun's own, plus its hour angle); and the azimuth the
 * meridian's south lies at in the scene, the sun's arc's turn (sunPatch).
 */
export function skyTurn(L: Pick<LightingState, 'sunAzimuth' | 'sunElevation' | 'sunSeason'> & Partial<Pick<LightingState, 'sunTime'>>): {
  siderealTime: number
  turn: number
} {
  const hour = clockHour(L)
  const siderealTime = equatorial(SUN_LONGITUDE[L.sunSeason]).ra + 15 * (hour - 12)
  return { siderealTime: wrap(siderealTime), turn: wrap(L.sunAzimuth - sunAt(hour, L.sunSeason).swing) }
}

/**
 * The physical sky's moon as the clock places it, turned with the sun's arc (sunPatch), or null: not
 * the physical sky, or the moon off. A sun placed by hand gives the clock the hour its height comes
 * at in the afternoon, or midnight under the horizon past where the season takes it.
 */
export function moonPlace(L: MoonState): MoonPlace | null {
  if (L.envSource !== 'sky' || !L.moonEnabled) return null
  const hour = clockHour(L)
  const m = moonAt(hour, L.sunSeason, L.moonPhase ?? 0.5)
  const azimuth = wrap(L.sunAzimuth + m.swing - sunAt(hour, L.sunSeason).swing)
  // the phase angle from where the two stand, as the renderer works it out
  const s = unit(L.sunAzimuth, L.sunElevation)
  const v = unit(azimuth, m.elevation)
  const cos = Math.max(-1, Math.min(1, s[0] * v[0] + s[1] * v[1] + s[2] * v[2]))
  const phaseAngle = 180 - deg(Math.acos(cos))
  const share = moonLightShare(phaseAngle)
  const light = m.elevation > 0 && share * skyLight(m.elevation) > skyLight(L.sunElevation)
  return { azimuth, elevation: m.elevation, phaseAngle, share, light }
}

type Metered = Pick<LightingState, 'envSource' | 'sunElevation' | 'sunAzimuth' | 'sunEnabled' | 'exposureFollowsSun' | 'background'> &
  Partial<Pick<LightingState, 'sunSeason' | 'sunTime' | 'moonEnabled' | 'moonPhase' | 'nightSky'>>

/** A body's albedo: the luminance of its colour, linear. */
function bodyAlbedo(hex: string): number {
  const [r, g, b] = hexToRgb(hex).map((c) => {
    const v = c / 255
    return v <= 0.04045 ? v / 12.92 : ((v + 0.055) / 1.055) ** 2.4
  })
  return 0.2126 * r + 0.7152 * g + 0.0722 * b
}

/**
 * A body's light on a surface facing it, against the sun's above the air: its face lit as the renderer
 * draws it (world_bodies.h.slang worldBodyShade: Lommel-Seeliger with a Lambert share), summed over
 * the sphere as the figures see it, as fv_world_light.cpp sums it, without its markings (about 1 on
 * average), eclipses or the light the others give its dark side. The sun toward `sunAzimuth`,
 * `sunElevation`, degrees as a body's own. `steps` a side of the sum's grid.
 */
export function bodyLight(b: BackdropBody, sunAzimuth: number, sunElevation: number, steps = 24): number {
  const d = b.distance
  const r = Math.min(b.radius, 0.999 * d)
  const w = unit(b.azimuth, b.elevation)
  const centre = w.map((x) => x * d)
  const sun = unit(sunAzimuth, sunElevation)
  const sin2 = (r * r) / (d * d)
  const omc = sin2 / (1 + Math.sqrt(1 - sin2))
  const cross = (a: number[], c: number[]) => [a[1] * c[2] - a[2] * c[1], a[2] * c[0] - a[0] * c[2], a[0] * c[1] - a[1] * c[0]]
  const dot = (a: number[], c: number[]) => a[0] * c[0] + a[1] * c[1] + a[2] * c[2]
  const norm = (a: number[]) => {
    const l = Math.hypot(a[0], a[1], a[2])
    return a.map((x) => x / l)
  }
  const u = norm(Math.abs(w[0]) < 0.9 ? cross(w, [1, 0, 0]) : cross(w, [0, 0, 1]))
  const v = cross(w, u)
  let sum = 0
  for (let a = 0; a < steps; a++) {
    const down = (omc * (a + 0.5)) / steps
    const sinT = Math.sqrt(Math.max(down * (2 - down), 0))
    for (let c = 0; c < steps; c++) {
      const phi = (2 * Math.PI * (c + 0.5)) / steps
      const dir = [0, 1, 2].map((k) => u[k] * sinT * Math.cos(phi) + v[k] * sinT * Math.sin(phi) + w[k] * (1 - down))
      // where it enters the sphere, by the centre's distance from the ray (no squares of its distance)
      const along = dot(dir, centre)
      const off = centre.map((x, k) => x - dir[k] * along)
      const disc = r * r - dot(off, off)
      if (disc < 0) continue
      const t = along - Math.sqrt(disc)
      const n = dir.map((x, k) => (x * t - centre[k]) / r)
      const cosSun = dot(n, sun)
      if (cosSun <= 0) continue
      const cosEye = Math.max(-dot(n, dir), 0)
      const seeliger = cosSun / Math.max(cosSun + cosEye, 1e-4)
      sum += (0.6 * 2 * seeliger + 0.4 * cosSun) / Math.PI
    }
  }
  return bodyAlbedo(b.color) * sum * ((2 * Math.PI * omc) / (steps * steps))
}

/**
 * The bodies' light on the figure, against the studio's, as skyLight has the sun's: each one's share
 * of the sun as a sun where it stands, its sky with it (the renderer lights the air by it too). None
 * under the horizon.
 */
export function bodiesLight(L: Pick<LightingState, 'sunAzimuth' | 'sunElevation'>, bodies: readonly BackdropBody[]): number {
  let light = 0
  for (const b of bodies) if (b.elevation > -2) light += bodyLight(b, L.sunAzimuth, L.sunElevation) * skyLight(b.elevation)
  return light
}

/**
 * A moonless night's light on the figure, as skyLight has it: its sky's glow, 2e-4 cd/m^2 at the zenith
 * and thicker toward the horizon (night_sky.h.slang), some 6e-4 lux, against the sun's above the air.
 */
export const NIGHT_GLOW_LIGHT = 7.5e-9

/**
 * The physical sky's meter: `figure`, what the exposure is multiplied by for the light reaching the
 * figure (the sun going down, or off as in a shade, where a camera would meter again), less the
 * dimming dusk keeps; and `k`, that held back, as the sun goes behind the figure, so the glow
 * behind it keeps its colour, the figure going darker against it as a sunset's does. Never below 1,
 * so full daylight is as it is; 1 for every other environment. A camera in front of the figure
 * (azimuth 0) is taken; a solid background shows no sky to hold back for.
 */
export function skyMeter(L: Metered, bodies: readonly BackdropBody[] = skyBodies): { k: number; figure: number } {
  if (L.envSource !== 'sky' || !L.exposureFollowsSun) return { k: 1, figure: 1 }
  // the moon's light beside the twilight's: all of it once it is the sky's light, its sky's alone before
  const moon = L.sunSeason ? moonPlace({ ...L, sunSeason: L.sunSeason }) : null
  const moonLight = moon && moon.elevation > -2 ? moon.share * skyLight(moon.elevation, moon.light) : 0
  const glow = L.envSource === 'sky' && L.nightSky && L.sunElevation < 0 ? NIGHT_GLOW_LIGHT : 0
  // a planet's other bodies, which light it as the moon does, a giant's as an overcast day
  const bodyLight = bodiesLight(L, bodies)
  const bodyLit = bodyLight > skyLight(L.sunElevation, L.sunEnabled)
  const light = skyLight(L.sunElevation, L.sunEnabled) + moonLight + glow + bodyLight
  // a night without the moon's light is lit by its sky alone, as bright as the figure it lights: two
  // stops more of the dark keep it a night's sky, stars on it
  const moonless = glow > 0 && !moon?.light && !bodyLit ? 2 * Math.min(1, Math.max(0, (-L.sunElevation - 12) / 6)) : 0
  const figure = Math.max(1, 2 ** -(along(DIMMING, L.sunElevation) + moonless) / light)
  // by moonlight (or a body's) the figure is metered as it is: a moon's glow round it is no sunset to keep
  if (moon?.light || bodyLit) return { k: figure, figure }
  // 0 with the sun beside the figure or in front of it, 1 straight behind
  const behind = L.background === 'color' ? 0 : Math.max(0, -Math.cos((L.sunAzimuth * Math.PI) / 180)) ** 2
  const ceiling = SKY_CEILING / Math.exp(along(BACKLIT_LOG, L.sunElevation))
  const k = Math.max(1, figure ** (1 - behind) * Math.min(figure, ceiling) ** behind)
  return { k, figure }
}

/** What the exposure is multiplied by under the physical sky (skyMeter's `k`); 1 for every other environment. */
export function sunExposure(L: Metered): number {
  return skyMeter(L).k
}

/** The panel's sun strength the tables were measured at (the renderer's own sun, unscaled). */
const TABLE_SUN = 2.2

/**
 * Of a clear sky's light on the figure, the share the sky gives rather than the sun, at the panel's sun
 * (by the tables above: the shade's light against the sunlit's, the sun's part scaled by its strength).
 * What a cloud over the sun leaves: the renderer measures how the clouds change each part and opens
 * the exposure for what they take (fv_lighting.cpp cloudLight). 1 with the sun off, or under the horizon.
 */
export function skyShare(
  L: Pick<LightingState, 'sunElevation' | 'sunEnabled' | 'sunIntensity'> &
    Partial<Pick<LightingState, 'envSource' | 'sunAzimuth' | 'sunSeason' | 'sunTime' | 'moonEnabled' | 'moonPhase'>>,
): number {
  // by moonlight, the moon's direct light against its sky's, as a sun's at its height would be
  const moon = L.envSource && L.sunSeason && L.sunAzimuth !== undefined ? moonPlace({ ...L, envSource: L.envSource, sunSeason: L.sunSeason, sunAzimuth: L.sunAzimuth }) : null
  if (moon?.light) {
    const sky = skyLight(moon.elevation, false)
    return Math.min(1, sky / Math.max(sky, skyLight(moon.elevation)))
  }
  if (!L.sunEnabled || L.sunElevation <= 0) return 1
  const sky = skyLight(L.sunElevation, false)
  const sun = Math.max(0, skyLight(L.sunElevation) - sky) * (L.sunIntensity / TABLE_SUN)
  return sky + sun > 0 ? Math.min(1, sky / (sky + sun)) : 1
}
