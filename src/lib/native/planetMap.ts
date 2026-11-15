/**
 * A planet's map (the renderer's `planet.map`, protocol 85): a window of latitude and longitude the
 * renderer draws as an image, north up, and what stands on the planet and what its file says of it,
 * which the map draws over the image. The window's sums are here: where a latitude and longitude are in
 * it, zooming about a point, panning, and the outline of a feature or a region on the sphere.
 *
 * Latitude and longitude in degrees, as a planet file writes them ([latitude, longitude]); a window's
 * longitude may run past ±180, and is taken round. A pixel spans the window's longitude over its width,
 * so a window is true to shape at its middle when its longitude spans its latitude's times its width
 * over its height, over the cosine of its middle's latitude (`square`).
 */

export type LatLon = [number, number]

/** Degrees: west to east, south to north. */
export interface MapView {
  west: number
  east: number
  south: number
  north: number
}

export interface MapFeature {
  kind: string
  name: string
  from: LatLon
  to: LatLon
  /** Kilometres from its line. */
  width: number
}

export interface MapRegion extends Omit<MapFeature, 'kind'> {
  amount: number
  kinds: Record<string, number>
}

export interface MapPlace {
  at: LatLon
  kind: string
  name?: string
}

/** The renderer's answer. */
export interface PlanetMap {
  /** A PNG, in base64. */
  image: string
  width: number
  height: number
  /** Metres a pixel spans north to south. */
  metres: number
  /** Kilometres. */
  radius: number
  /** Where the figures stand. */
  site: LatLon
  features: MapFeature[]
  regions: MapRegion[]
  places: MapPlace[]
  unplaced: string[]
}

const RAD = Math.PI / 180

const clamp = (x: number, lo: number, hi: number) => Math.min(Math.max(x, lo), hi)

/** A longitude in -180 to 180. */
export function wrapLongitude(lon: number): number {
  return lon - 360 * Math.round(lon / 360)
}

export function centreOf(v: MapView): LatLon {
  return [(v.south + v.north) / 2, (v.west + v.east) / 2]
}

/**
 * A window `tall` degrees of latitude about `centre`, true to shape at its middle for a picture
 * `width` by `height`: never past a pole (it moves instead), never more than once round.
 */
export function viewAround(centre: LatLon, tall: number, width: number, height: number): MapView {
  const t = clamp(tall, 1e-4, 180)
  const south = clamp(centre[0] - t / 2, -90, 90 - t)
  const north = south + t
  const middle = (south + north) / 2
  const wide = Math.min(360, (t * (width / Math.max(height, 1))) / Math.max(Math.cos(middle * RAD), 0.05))
  return { west: centre[1] - wide / 2, east: centre[1] + wide / 2, south, north }
}

/** The whole planet, once round, its poles cut where the picture is wider than two to one. */
export function wholePlanet(width: number, height: number): MapView {
  const tall = Math.min(180, (360 * height) / Math.max(width, 1))
  return { west: -180, east: 180, south: -tall / 2, north: tall / 2 }
}

/** The same window made true to shape at its middle (after a pan north or south). */
export function square(v: MapView, width: number, height: number): MapView {
  return viewAround(centreOf(v), v.north - v.south, width, height)
}

/** Where a latitude and longitude are in the picture, pixels from its north-west corner. */
export function pointIn(v: MapView, width: number, height: number, at: LatLon): [number, number] {
  const middle = (v.west + v.east) / 2
  const lon = at[1] + 360 * Math.round((middle - at[1]) / 360)
  return [((lon - v.west) / (v.east - v.west)) * width, ((v.north - at[0]) / (v.north - v.south)) * height]
}

/** The latitude and longitude at a point of the picture. */
export function latLonAt(v: MapView, width: number, height: number, x: number, y: number): LatLon {
  return [v.north - ((v.north - v.south) * y) / height, wrapLongitude(v.west + ((v.east - v.west) * x) / width)]
}

/**
 * Zoomed by `factor` (under 1 nearer) about the point (x, y), which stays where it is; never nearer
 * than `least` degrees tall nor wider than the whole planet.
 */
export function zoomAt(v: MapView, width: number, height: number, x: number, y: number, factor: number, least: number): MapView {
  const at = [v.north - ((v.north - v.south) * y) / height, v.west + ((v.east - v.west) * x) / width]
  const tall = clamp((v.north - v.south) * factor, least, 180)
  const north = clamp(at[0] + (tall * y) / height, -90 + tall, 90)
  const south = north - tall
  const middle = (south + north) / 2
  const wide = Math.min(360, (tall * (width / height)) / Math.max(Math.cos(middle * RAD), 0.05))
  const west = at[1] - (wide * x) / width
  return { west, east: west + wide, south, north }
}

/** Moved by a drag of (dx, dy) pixels: the ground follows the pointer. */
export function panBy(v: MapView, width: number, height: number, dx: number, dy: number): MapView {
  const tall = v.north - v.south
  const north = clamp(v.north + (dy * tall) / height, -90 + tall, 90)
  const shift = (-dx * (v.east - v.west)) / width
  // (the longitude kept within a turn of 0, so a long drag never runs it away)
  const west = wrapLongitude(v.west + shift + (v.east - v.west) / 2) - (v.east - v.west) / 2
  return { west, east: west + (v.east - v.west), south: north - tall, north }
}

/** Degrees between grid lines for a window `tall` degrees: a few lines across it. */
export function gridStep(tall: number): number {
  for (const step of [30, 15, 10, 5, 2, 1, 0.5, 0.2, 0.1, 0.05, 0.02, 0.01]) if (tall / step >= 3.5) return step
  return 0.005
}

/** A latitude and longitude as a planet file writes them, as fine as a pixel of `degreesAPixel` needs. */
export function formatLatLon(at: LatLon, degreesAPixel: number): string {
  const places = clamp(Math.ceil(-Math.log10(Math.max(degreesAPixel, 1e-6))), 1, 4)
  return `[${at[0].toFixed(places)}, ${wrapLongitude(at[1]).toFixed(places)}]`
}

// ---- on the sphere -----------------------------------------------------------------------------------

type Vec = [number, number, number]

const dirOf = (at: LatLon): Vec => {
  const lat = at[0] * RAD
  const lon = at[1] * RAD
  return [Math.cos(lat) * Math.cos(lon), Math.sin(lat), Math.cos(lat) * Math.sin(lon)]
}
const latLonOf = (d: Vec): LatLon => {
  const l = Math.hypot(d[0], d[1], d[2])
  return [Math.asin(clamp(d[1] / l, -1, 1)) / RAD, Math.atan2(d[2], d[0]) / RAD]
}
const add = (a: Vec, b: Vec, s: number): Vec => [a[0] + b[0] * s, a[1] + b[1] * s, a[2] + b[2] * s]
const scale = (a: Vec, s: number): Vec => [a[0] * s, a[1] * s, a[2] * s]
const cross = (a: Vec, b: Vec): Vec => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]]
const dot = (a: Vec, b: Vec) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2]
const unit = (a: Vec): Vec => scale(a, 1 / Math.hypot(a[0], a[1], a[2]))

/** Two unit directions square to `d`. */
function tangents(d: Vec): [Vec, Vec] {
  const a = unit(cross(Math.abs(d[1]) < 0.9 ? [0, 1, 0] : [1, 0, 0], d))
  return [a, cross(d, a)]
}

/**
 * The edge of what reaches `widthKm` from the line of a feature or a region (a point where `from` and
 * `to` are the same, else the short arc between them) on a planet of `radiusKm`: a closed ring of
 * latitudes and longitudes, its longitudes running on without a jump at ±180.
 */
export function outline(from: LatLon, to: LatLon, widthKm: number, radiusKm: number, steps = 72): LatLon[] {
  const a = dirOf(from)
  const b = dirOf(to)
  const angle = widthKm / radiusKm
  const ring: Vec[] = []
  const span = Math.acos(clamp(dot(a, b), -1, 1))
  if (span < 1e-9) {
    const [u, v] = tangents(a)
    for (let k = 0; k < steps; k++) {
      const turn = (2 * Math.PI * k) / steps
      ring.push(unit(add(scale(a, Math.cos(angle)), add(scale(u, Math.cos(turn)), v, Math.sin(turn)), Math.sin(angle))))
    }
  } else {
    // along one side, round the far end, back along the other, round the near end
    const n = unit(cross(a, b))
    const at = (t: number): Vec => unit(add(scale(a, Math.sin((1 - t) * span)), b, Math.sin(t * span)))
    const half = Math.max(8, Math.round(steps / 4))
    const side = (s: number) => {
      const out: Vec[] = []
      for (let k = 0; k <= half; k++) {
        const t = s > 0 ? k / half : 1 - k / half
        out.push(unit(add(scale(at(t), Math.cos(angle)), n, s * Math.sin(angle))))
      }
      return out
    }
    const cap = (centre: Vec, start: number) => {
      // half a circle about an end, from one side (+n) to the other, outward
      const out: Vec[] = []
      const along = unit(cross(n, centre))
      for (let k = 1; k < half; k++) {
        const turn = start + (Math.PI * k) / half
        const dir = add(scale(n, Math.cos(turn)), along, Math.sin(turn))
        out.push(unit(add(scale(centre, Math.cos(angle)), dir, Math.sin(angle))))
      }
      return out
    }
    ring.push(...side(1), ...cap(b, 0), ...side(-1), ...cap(a, Math.PI))
  }
  // longitudes that run on: each within half a turn of the one before
  const out: LatLon[] = []
  for (const d of ring) {
    const [lat, lon] = latLonOf(d)
    const before = out.length ? out[out.length - 1][1] : lon
    out.push([lat, lon + 360 * Math.round((before - lon) / 360)])
  }
  return out
}

/** Kilometres between two latitudes and longitudes on a planet of `radiusKm`. */
export function distanceKm(a: LatLon, b: LatLon, radiusKm: number): number {
  return Math.acos(clamp(dot(dirOf(a), dirOf(b)), -1, 1)) * radiusKm
}

/**
 * Kilometres from a latitude and longitude to the line of a feature or a region (a point where `from`
 * and `to` are the same, else the short arc between them), as the renderer's distanceFrom measures it.
 */
export function distanceFromLineKm(p: LatLon, from: LatLon, to: LatLon, radiusKm: number): number {
  const d = dirOf(p)
  const a = dirOf(from)
  const b = dirOf(to)
  const across = cross(a, b)
  const l = Math.hypot(across[0], across[1], across[2])
  if (l < 1e-12) return distanceKm(p, from, radiusKm)
  const n = scale(across, 1 / l)
  // the nearest point of the great circle, if it lies between the ends; else the nearer end
  const onCircle = unit(add(d, n, -dot(d, n)))
  const within = dot(cross(a, onCircle), n) >= 0 && dot(cross(onCircle, b), n) >= 0
  if (within) return Math.asin(clamp(Math.abs(dot(d, n)), 0, 1)) * radiusKm
  return Math.min(distanceKm(p, from, radiusKm), distanceKm(p, to, radiusKm))
}
