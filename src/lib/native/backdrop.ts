// The backdrop (the World tab) as the native renderer's `backdrop.set` patch, its `backdrop` topic back
// into the panel, and a saved one read (native/vk_gltf_renderer/src/fv_backdrop_state.hpp). A state of
// its own since protocol 70: before, it was a section of the lighting and its values sat among the
// raster options, where settings and scene files saved until then still have them (backdropFromRaster).

import { defaultBackdrop, defaultBody, type BackdropBody, type BackdropKind, type BackdropOptions } from '../options'

/** Whether it stands: `missing`, the kit folder has no plants; `loading`, they are being read. */
export type BackdropState = 'off' | 'missing' | 'loading' | 'ready'

/** The renderer's `backdrop` topic: the state, with whether it stands and how many plants it placed (read-only). */
export interface BackdropTopic extends BackdropOptions {
  state?: BackdropState
  plants?: number
  /** Degrees north, where the figures stand on a planet that stands; null otherwise. */
  latitude?: number | null
  /** How many places a planet has (protocol 82), and the one nearest the figures: its middle in the scene, how far it reaches, metres, and its name when the planet file gives it one. */
  settled?: number
  nearest?: { at: number[]; radius: number; name?: string } | null
}

export const BACKDROP_KINDS: readonly BackdropKind[] = ['none', 'meadow', 'forest', 'planet']

/** Whether a kind is planted from the downloaded plants: a planet is bare, and stands without them. */
export const needsPlants = (kind: BackdropKind) => kind === 'meadow' || kind === 'forest'
/** Whether a kind is planted with the downloaded plants when they are there: the land, which needs them, and a planet, which stands bare without. */
export const usesPlants = (kind: BackdropKind) => needsPlants(kind) || kind === 'planet'

/** The sliders' ranges, which are the renderer's (fv_backdrop_state.cpp applyPatch). */
export const BACKDROP_RANGES = {
  size: [20, 200],
  density: [0.25, 2],
  relief: [0, 2],
  air: [1, 20],
  wind: [0, 100],
  radius: [2, 100],
  sea: [0, 0.9],
  waves: [0, 1],
  places: [0, 2],
} as const satisfies Partial<Record<keyof BackdropOptions, readonly [number, number]>>

/** A body's ranges, which are the renderer's too, and how many a planet's sky holds. */
export const BODY_RANGES = { radius: [0.05, 5000], distance: [1, 1e7], elevation: [-90, 90] } as const
export const MAX_BODIES = 4

/** The seeds the renderer takes: Shuffle wraps round at the end. */
export const BACKDROP_SEEDS = 1 << 20

/** The next arrangement after `seed`. */
export const nextSeed = (seed: number) => (seed + 1) % (BACKDROP_SEEDS + 1)

/** Everything the panel sets, as one patch. */
export function backdropPatch(B: BackdropOptions): BackdropOptions {
  return {
    kind: B.kind,
    seed: B.seed,
    size: B.size,
    density: B.density,
    relief: B.relief,
    air: B.air,
    mature: B.mature,
    wind: B.wind,
    windFrom: B.windFrom,
    radius: B.radius,
    sea: B.sea,
    waves: B.waves,
    places: B.places,
    planet: B.planet,
    bodies: B.bodies.map((b) => ({ ...b })),
  }
}

/** A planet file's id: its name without the .json, nothing of a path in it (the renderer refuses any other). */
const PLANET_ID = /^[A-Za-z0-9_-]{0,64}$/

const isObj = (v: unknown): v is Record<string, unknown> => !!v && typeof v === 'object' && !Array.isArray(v)
const num = (v: unknown, lo: number, hi: number): number | undefined => (typeof v === 'number' && Number.isFinite(v) ? Math.min(hi, Math.max(lo, v)) : undefined)
/** Degrees wrapped to [-180, 180), as the renderer wraps them. */
const wrapped = (v: unknown): number | undefined => (typeof v === 'number' && Number.isFinite(v) ? ((((v + 180) % 360) + 360) % 360) - 180 : undefined)

/** A body from what was saved or sent: each value within its range, what is missing the default's. */
function readBody(v: unknown): BackdropBody {
  const o = isObj(v) ? v : {}
  const radius = num(o.radius, ...BODY_RANGES.radius) ?? defaultBody.radius
  return {
    radius,
    // no nearer than twice its radius, as the renderer keeps it
    distance: Math.max(num(o.distance, ...BODY_RANGES.distance) ?? defaultBody.distance, 2 * radius),
    azimuth: wrapped(o.azimuth) ?? defaultBody.azimuth,
    elevation: num(o.elevation, ...BODY_RANGES.elevation) ?? defaultBody.elevation,
    color: typeof o.color === 'string' && /^#[0-9a-f]{6}$/i.test(o.color) ? o.color : defaultBody.color,
    kind: o.kind === 'gas' ? 'gas' : 'rock',
  }
}

/** What of `v` is a backdrop's values, each within its range; what isn't one is left out. */
function read(v: Record<string, unknown>): Partial<BackdropOptions> {
  const R = BACKDROP_RANGES
  const seed = num(v.seed, 0, BACKDROP_SEEDS)
  const out: { [K in keyof BackdropOptions]: BackdropOptions[K] | undefined } = {
    kind: BACKDROP_KINDS.includes(v.kind as BackdropKind) ? (v.kind as BackdropKind) : undefined,
    seed: seed === undefined ? undefined : Math.round(seed),
    size: num(v.size, ...R.size),
    density: num(v.density, ...R.density),
    relief: num(v.relief, ...R.relief),
    air: num(v.air, ...R.air),
    mature: typeof v.mature === 'boolean' ? v.mature : undefined,
    wind: num(v.wind, ...R.wind),
    windFrom: wrapped(v.windFrom),
    radius: num(v.radius, ...R.radius),
    sea: num(v.sea, ...R.sea),
    waves: num(v.waves, ...R.waves),
    places: num(v.places, ...R.places),
    planet: typeof v.planet === 'string' && PLANET_ID.test(v.planet) ? v.planet : undefined,
    bodies: Array.isArray(v.bodies) ? v.bodies.slice(0, MAX_BODIES).map(readBody) : undefined,
  }
  return Object.fromEntries(Object.entries(out).filter(([, x]) => x !== undefined))
}

/** The topic as panel values; null when it isn't a backdrop topic (a renderer from before protocol 70 has none). */
export function backdropFromTopic(topic: unknown): Partial<BackdropOptions> | null {
  return isObj(topic) && typeof topic.kind === 'string' ? read(topic) : null
}

/** Whether the backdrop stands, and how many plants it placed, from the topic. */
export function backdropStanding(topic: unknown): { state: BackdropState; plants: number } {
  const t = isObj(topic) ? (topic as Partial<BackdropTopic>) : {}
  return { state: t.state ?? 'off', plants: typeof t.plants === 'number' ? t.plants : 0 }
}

/** What people left on a planet, from the topic: how many places, and where the nearest stands and its name if it has one (null with none). */
export function backdropPlaces(topic: unknown): { settled: number; nearest: { at: [number, number, number]; radius: number; name?: string } | null } {
  const t = isObj(topic) ? (topic as Partial<BackdropTopic>) : {}
  const n = t.nearest
  const at = n && Array.isArray(n.at) && n.at.length === 3 && n.at.every((x) => typeof x === 'number' && Number.isFinite(x)) ? (n.at as [number, number, number]) : null
  return {
    settled: typeof t.settled === 'number' ? t.settled : 0,
    nearest:
      at && n && typeof n.radius === 'number' && Number.isFinite(n.radius)
        ? { at, radius: n.radius, ...(typeof n.name === 'string' && n.name ? { name: n.name } : {}) }
        : null,
  }
}

/**
 * A view of a place from its edge: the camera at the rim of its clearing, on the side the figures
 * are on, raised a little to see over what stands in it.
 */
export function viewOfPlace(place: { at: [number, number, number]; radius: number }): { position: [number, number, number]; target: [number, number, number] } {
  const [x, y, z] = place.at
  const away = Math.hypot(x, z) || 1
  const off = Math.max(place.radius - 4, 0)
  return { position: [x - (x / away) * off, y + 0.12 * place.radius + 4, z - (z / away) * off], target: [x, y + 4, z] }
}

/** A place the World tab's Go to goes to on a planet (`planet.places`, protocol 88): where the figures stand (kind `home`),
 * what its file names (`place`, `region`, a feature's kind), or the nearest ground of a biome (`ground`). `site` is a named
 * place's, which planet.goto stands before; `distance` metres from the figures round the planet. */
export interface PlanetSpot {
  name: string
  kind: string
  at: [number, number]
  distance: number
  site?: number
}

/** The places of a `planet.places` reply: those whole enough to go to, in its order. */
export function readPlanetSpots(reply: unknown): PlanetSpot[] {
  const list = isObj(reply) && Array.isArray(reply.places) ? reply.places : []
  const finite = (x: unknown): x is number => typeof x === 'number' && Number.isFinite(x)
  return list.flatMap((p: unknown): PlanetSpot[] => {
    if (!isObj(p) || typeof p.name !== 'string' || !p.name || typeof p.kind !== 'string') return []
    const at = p.at
    if (!Array.isArray(at) || at.length !== 2 || !at.every(finite)) return []
    return [{ name: p.name, kind: p.kind, at: [at[0], at[1]], distance: finite(p.distance) ? p.distance : 0, ...(Number.isInteger(p.site) && (p.site as number) >= 0 ? { site: p.site as number } : {}) }]
  })
}

/** A Go to entry as the list shows it: its name with a capital, and how far it is unless it is where the figures stand. */
export function planetSpotLabel(p: PlanetSpot): string {
  const name = p.name.charAt(0).toUpperCase() + p.name.slice(1)
  if (p.kind === 'home') return name
  const far = p.distance >= 10_000 ? `${Math.round(p.distance / 1000)} km` : p.distance >= 1000 ? `${(p.distance / 1000).toFixed(1)} km` : `${Math.round(p.distance)} m`
  return `${name} · ${far}`
}

/** What planet.goto is sent to go to a place of the list. */
export function planetGotoArgs(p: PlanetSpot): Record<string, unknown> {
  return { at: p.at, kind: p.kind, ...(p.site !== undefined ? { site: p.site } : {}) }
}

/** The other bodies in a planet's sky from the topic, while a planet stands (its `latitude` says so); null otherwise. */
export function backdropBodies(topic: unknown): BackdropBody[] | null {
  const t = isObj(topic) ? (topic as Partial<BackdropTopic>) : {}
  if (backdropLatitude(topic) === null || !Array.isArray(t.bodies)) return null
  return t.bodies.slice(0, MAX_BODIES).map(readBody)
}

/** Where on a planet the figures stand, degrees north, from the topic; null with no planet standing. */
export function backdropLatitude(topic: unknown): number | null {
  const t = isObj(topic) ? (topic as Partial<BackdropTopic>) : {}
  return typeof t.latitude === 'number' && Number.isFinite(t.latitude) ? t.latitude : null
}

/**
 * A saved backdrop (the settings', a scene file's) whole: what it holds over the defaults, so one
 * saved before a value was added has that value's default, and nothing saved is none.
 */
export function readBackdrop(saved: unknown): BackdropOptions {
  return { ...defaultBackdrop, ...(isObj(saved) ? read(saved) : {}) }
}

/** The raster options' names for the backdrop's values, as they were saved before it was its own. */
const RASTER_KEYS: Record<keyof BackdropOptions, string> = {
  kind: 'backdrop',
  seed: 'backdropSeed',
  size: 'backdropSize',
  density: 'backdropDensity',
  relief: 'backdropRelief',
  air: 'backdropAir',
  mature: 'backdropMature',
  wind: 'backdropWind',
  windFrom: 'backdropWindFrom',
  // (a planet came after the backdrop was its own: these were never saved there)
  radius: 'backdropRadius',
  sea: 'backdropSea',
  waves: 'backdropWaves',
  places: 'backdropPlaces',
  planet: 'backdropPlanet',
  bodies: 'backdropBodies',
}

/**
 * The backdrop saved among raster options (settings and scene files from before it was its own), as
 * a saved backdrop for readBackdrop; null when they hold none.
 */
export function backdropFromRaster(raster: unknown): Record<string, unknown> | null {
  if (!isObj(raster) || !(RASTER_KEYS.kind in raster)) return null
  return Object.fromEntries((Object.entries(RASTER_KEYS) as [keyof BackdropOptions, string][]).filter(([, old]) => old in raster).map(([key, old]) => [key, raster[old]]))
}

/** Raster options without the backdrop's values that were once saved among them. */
export function withoutBackdrop<T extends object>(raster: T): T {
  const old = new Set(Object.values(RASTER_KEYS))
  return Object.fromEntries(Object.entries(raster).filter(([k]) => !old.has(k))) as T
}
