// The backdrop (the World tab) as the native renderer's `backdrop.set` patch, its `backdrop` topic back
// into the panel, and a saved one read (native/vk_gltf_renderer/src/fv_backdrop_state.hpp). A state of
// its own since protocol 70: before, it was a section of the lighting and its values sat among the
// raster options, where settings and scene files saved until then still have them (backdropFromRaster).

import { defaultBackdrop, type BackdropKind, type BackdropOptions } from '../options'

/** Whether it stands: `missing`, the kit folder has no plants; `loading`, they are being read. */
export type BackdropState = 'off' | 'missing' | 'loading' | 'ready'

/** The renderer's `backdrop` topic: the state, with whether it stands and how many plants it placed (read-only). */
export interface BackdropTopic extends BackdropOptions {
  state?: BackdropState
  plants?: number
}

export const BACKDROP_KINDS: readonly BackdropKind[] = ['none', 'meadow', 'forest', 'planet']

/** Whether a kind is planted from the downloaded plants: a planet is bare, and stands without them. */
export const needsPlants = (kind: BackdropKind) => kind === 'meadow' || kind === 'forest'

/** The sliders' ranges, which are the renderer's (fv_backdrop_state.cpp applyPatch). */
export const BACKDROP_RANGES = {
  size: [20, 200],
  density: [0.25, 2],
  relief: [0, 2],
  air: [1, 20],
  wind: [0, 100],
  radius: [2, 100],
  sea: [0, 0.9],
} as const satisfies Partial<Record<keyof BackdropOptions, readonly [number, number]>>

/** The seeds the renderer takes: Shuffle wraps round at the end. */
export const BACKDROP_SEEDS = 1 << 20

/** The next arrangement after `seed`. */
export const nextSeed = (seed: number) => (seed + 1) % (BACKDROP_SEEDS + 1)

/** Everything the panel sets, as one patch. */
export function backdropPatch(B: BackdropOptions): BackdropOptions {
  return { kind: B.kind, seed: B.seed, size: B.size, density: B.density, relief: B.relief, air: B.air, mature: B.mature, wind: B.wind, windFrom: B.windFrom, radius: B.radius, sea: B.sea }
}

const isObj = (v: unknown): v is Record<string, unknown> => !!v && typeof v === 'object' && !Array.isArray(v)
const num = (v: unknown, lo: number, hi: number): number | undefined => (typeof v === 'number' && Number.isFinite(v) ? Math.min(hi, Math.max(lo, v)) : undefined)
/** Degrees wrapped to [-180, 180), as the renderer wraps them. */
const wrapped = (v: unknown): number | undefined => (typeof v === 'number' && Number.isFinite(v) ? ((((v + 180) % 360) + 360) % 360) - 180 : undefined)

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
