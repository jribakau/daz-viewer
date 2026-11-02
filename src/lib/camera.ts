// A physical camera's exposure: the light its aperture (the lens's f-stop), shutter and ISO let in,
// against the scene's luminance, as Lagarde and de Rousiers have it ("Moving Frostbite to PBR",
// 2014): EV100 = log2(N² / t · 100 / S), and the luminance that fills the sensor 1.2 · 2^EV100.
//
// The renderer's light has its own units. The physical sky's, measured against published clear-sky
// daylight (sunPath.ts: a white card under the sun overhead takes 6.6 units for 120,000 lux), puts
// one unit of radiance at 18,000 cd/m². The studio and HDRIs are taken in the same units, so they
// stand as bright as daylight.

/** Real luminance, cd/m², for one unit of the renderer's radiance. */
export const CD_PER_UNIT = 18000

/** A camera's shutter speeds, third stops from 1/8000 s to 30 s, as its dial has them. */
export const SHUTTERS = [
  1 / 8000, 1 / 6400, 1 / 5000, 1 / 4000, 1 / 3200, 1 / 2500, 1 / 2000, 1 / 1600, 1 / 1250, 1 / 1000, 1 / 800, 1 / 640, 1 / 500,
  1 / 400, 1 / 320, 1 / 250, 1 / 200, 1 / 160, 1 / 125, 1 / 100, 1 / 80, 1 / 60, 1 / 50, 1 / 40, 1 / 30, 1 / 25, 1 / 20, 1 / 15,
  1 / 13, 1 / 10, 1 / 8, 1 / 6, 1 / 5, 1 / 4, 0.3, 0.4, 0.5, 0.6, 0.8, 1, 1.3, 1.6, 2, 2.5, 3.2, 4, 5, 6, 8, 10, 13, 15, 20, 25, 30,
]
/** The apertures a lens offers, f-numbers. */
export const APERTURES = [1.2, 1.4, 2, 2.8, 4, 5.6, 8, 11, 16, 22]

/** ISO, third stops. */
export const ISOS = [50, 64, 80, 100, 125, 160, 200, 250, 320, 400, 500, 640, 800, 1000, 1250, 1600, 2000, 2500, 3200, 4000, 5000, 6400, 8000, 10000, 12800, 25600]

/** EV100: the exposure value at ISO 100 that an aperture, shutter (seconds) and ISO make. */
export function ev100(aperture: number, shutter: number, iso: number): number {
  return Math.log2(((aperture * aperture) / shutter) * (100 / iso))
}

/** The renderer's exposure multiplier for a camera's settings. */
export function cameraExposure(aperture: number, shutter: number, iso: number): number {
  return CD_PER_UNIT / (1.2 * 2 ** ev100(aperture, shutter, iso))
}

/** The shutter time, seconds, that gives an exposure multiplier at an aperture and ISO. */
export function shutterFor(exposure: number, aperture: number, iso: number): number {
  return (exposure * 120 * aperture * aperture) / (CD_PER_UNIT * iso)
}

/** The shutter time a camera's dial can give: within its range. */
export const shutterLimit = (t: number) => Math.min(SHUTTERS[SHUTTERS.length - 1], Math.max(SHUTTERS[0], t))

/** A typed shutter time back to seconds: 1/250, 250 (a fraction's denominator), 2", 0.5 s; NaN for none. */
export function parseShutter(text: string): number {
  const t = text.trim().replace(/\s*s$/, '').replace(/"$/, '')
  const m = /^1\s*\/\s*(\d+(?:\.\d+)?)$/.exec(t)
  if (m) return 1 / Number(m[1])
  const v = Number(t)
  if (!Number.isFinite(v) || v <= 0) return NaN
  // a bare whole number past 30 is a camera's 1/250 read off its display
  return v > 30 ? 1 / v : v
}

/** A shutter time as a camera says it: 1/250, 0.6", 2". */
export function shutterLabel(t: number): string {
  if (t >= 0.3) return `${+t.toFixed(t < 1 ? 1 : t < 10 ? 1 : 0)}"`
  return `1/${Math.round(1 / t)}`
}

/** The stop on a dial nearest a value, on a log scale: its index; NaN for no value. */
export function nearestStop(stops: number[], v: number): number {
  if (!(v > 0) || !Number.isFinite(v)) return NaN
  let best = 0
  for (let i = 1; i < stops.length; i++) if (Math.abs(Math.log(stops[i] / v)) < Math.abs(Math.log(stops[best] / v))) best = i
  return best
}
