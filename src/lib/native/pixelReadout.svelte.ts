// The pixel readout (the renderer's view.inspect and its `inspect` topic, protocol 44): while it is on,
// a click in the viewport reads that pixel instead of selecting. What the camera ray meets there (a
// surface, the ground, the water), its material as the path tracer evaluates it (textures and vertex
// colour applied), and how bright the image is there: in cd/m² of the scene, and in stops from middle
// grey on screen at the current exposure. The renderer reads the pixel again a few times a second
// while the still refines, so the numbers settle as the image does.

import { CD_PER_UNIT } from '../camera'

export type Rgb = [number, number, number]

/** The renderer's `inspect` topic: one reading of the pixel asked for (null once the readout stops). */
export interface InspectTopic {
  /** the pixel asked for, in the frame's pixels as the app sent it */
  x: number
  y: number
  /** what the camera ray met first; null: nothing (the sky or the background) */
  hit: 'mesh' | 'ground' | 'water' | null
  /** what the image holds there, in the renderer's radiance units: a still's mean so far */
  radiance: Rgb
  /** the samples in that mean; 1 on a moving (DLSS) frame */
  samples: number
  /** that radiance's luminance after the exposure and white balance: what the tone curve takes, as the false-colour view bands it */
  exposed: number
  moving: boolean
  // the surface hit, as the selection names it
  prop?: string
  node?: number
  name?: string
  surface?: string
  // where, and its material there
  distance?: number
  position?: Rgb
  normal?: Rgb
  front?: boolean
  baseColor?: Rgb
  opacity?: number
  metallic?: number
  roughness?: number
  ior?: number
  specular?: number
  transmission?: number
  emission?: Rgb
  clearcoat?: number
  clearcoatRoughness?: number
  sheen?: number
  thickness?: number
  diffuseTransmission?: number
  /** a scattering medium's single-scattering albedo (skin, wax), where it scatters */
  subsurface?: Rgb
  uv?: [number, number]
}

/** Rec. 709 luminance of a linear colour. */
export function luminance([r, g, b]: Rgb): number {
  return 0.2126 * r + 0.7152 * g + 0.0722 * b
}

/** cd/m² of a radiance in the renderer's units. */
export function candelas(radiance: Rgb): number {
  return luminance(radiance) * CD_PER_UNIT
}

/** Stops from middle grey (0.18) of an exposed luminance, as the false-colour exposure view bands them; null for black. */
export function stopsFromGrey(exposed: number): number | null {
  return exposed > 0 && Number.isFinite(exposed) ? Math.log2(exposed / 0.18) : null
}

/** A number in three significant figures, without an exponent: 0.0123, 1.23, 123, 12300. */
export function figures(v: number): string {
  if (!Number.isFinite(v)) return '–'
  if (v === 0) return '0'
  const digits = Math.max(0, 2 - Math.floor(Math.log10(Math.abs(v))))
  return Math.abs(v) >= 1000 ? Math.round(v).toLocaleString('en-US') : v.toFixed(Math.min(digits, 6))
}

/** A linear colour in 0..1 as sRGB hex, for a swatch. */
export function srgbHex(rgb: Rgb): string {
  const enc = (c: number) => {
    const v = Math.min(1, Math.max(0, c))
    const s = v <= 0.0031308 ? 12.92 * v : 1.055 * v ** (1 / 2.4) - 0.055
    return Math.round(s * 255)
      .toString(16)
      .padStart(2, '0')
  }
  return `#${enc(rgb[0])}${enc(rgb[1])}${enc(rgb[2])}`
}

/** A row of the card: a label, its value, and a colour swatch for a colour. */
export interface ReadoutRow {
  label: string
  value: string
  swatch?: string
}

const largest = (c: Rgb) => Math.max(c[0], c[1], c[2])

/**
 * The material's rows, as the card lists them: the colour, roughness and metal always, the rest only
 * where the surface has it (an IOR where it reflects or refracts, transmission, emission in cd/m², a
 * coat, sheen, a scattering medium, opacity under 1, the face seen from behind).
 */
export function materialRows(t: InspectTopic): ReadoutRow[] {
  if (!t.hit) return []
  const rows: ReadoutRow[] = []
  const n = (v: number | undefined) => figures(v ?? 0)
  if (t.baseColor) rows.push({ label: 'Colour', value: `${t.baseColor.map((c) => c.toFixed(3)).join(' ')}`, swatch: srgbHex(t.baseColor) })
  rows.push({ label: 'Roughness', value: n(t.roughness) })
  rows.push({ label: 'Metal', value: n(t.metallic) })
  if ((t.specular ?? 0) > 0 || (t.transmission ?? 0) > 0) rows.push({ label: 'IOR', value: (t.ior ?? 0).toFixed(3) })
  if ((t.specular ?? 1) !== 1) rows.push({ label: 'Specular', value: n(t.specular) })
  if ((t.transmission ?? 0) > 0) rows.push({ label: 'Transmission', value: n(t.transmission) })
  if (t.emission && largest(t.emission) > 0) rows.push({ label: 'Emission', value: `${figures(candelas(t.emission))} cd/m²`, swatch: srgbHex(t.emission.map((c) => c / largest(t.emission!)) as Rgb) })
  if ((t.clearcoat ?? 0) > 0) rows.push({ label: 'Coat', value: `${n(t.clearcoat)}, roughness ${n(t.clearcoatRoughness)}` })
  if ((t.sheen ?? 0) > 0) rows.push({ label: 'Sheen', value: n(t.sheen) })
  if (t.subsurface) rows.push({ label: 'Subsurface', value: t.subsurface.map((c) => c.toFixed(3)).join(' '), swatch: srgbHex(t.subsurface) })
  if ((t.diffuseTransmission ?? 0) > 0) rows.push({ label: 'Translucency', value: n(t.diffuseTransmission) })
  if ((t.opacity ?? 1) < 1) rows.push({ label: 'Opacity', value: n(t.opacity) })
  if (t.front === false) rows.push({ label: 'Face', value: 'seen from behind' })
  return rows
}

/** The brightness line: cd/m², stops from middle grey, and how settled the reading is. */
export function brightness(t: InspectTopic): { candelas: string; stops: string; note: string } {
  const stops = stopsFromGrey(t.exposed)
  return {
    candelas: `${figures(candelas(t.radiance))} cd/m²`,
    stops: stops === null ? 'black' : `${stops >= 0 ? '+' : '−'}${Math.abs(stops).toFixed(1)} stops`,
    note: t.moving ? 'moving view: one sample, noisy' : `at ${t.samples.toLocaleString('en-US')} samples`,
  }
}

type Send = (args: { x: number | null; y?: number; w?: number; h?: number }) => Promise<unknown>
type SetSelect = (select: boolean) => void

export class PixelReadout {
  /** whether a click reads out the pixel (and selects nothing) */
  on = $state(false)
  /** where the card points, in the viewport's CSS pixels; null until a click */
  point = $state<{ x: number; y: number } | null>(null)
  /** the pixel last asked for, in the frame's pixels: a reading of another is an earlier click's */
  asked = $state<{ x: number; y: number } | null>(null)
  #send: Send
  #setSelect: SetSelect

  constructor(send: Send, setSelect: SetSelect) {
    this.#send = send
    this.#setSelect = setSelect
  }

  /** Clicks read out from now on; nothing is read until the first. */
  start() {
    if (this.on) return
    this.on = true
    this.point = this.asked = null
    this.#setSelect(false)
  }

  /** Reads the pixel a click hit: `at` in the frame's pixels (as input events go), `point` where to show it. */
  read(at: { x: number; y: number; w: number; h: number }, point: { x: number; y: number }) {
    if (!this.on) return
    this.point = point
    this.asked = { x: at.x, y: at.y }
    void this.#send({ x: at.x, y: at.y, w: at.w, h: at.h }).catch(() => {})
  }

  /** Whether a reading is of the pixel last asked for. */
  current(t: InspectTopic | null | undefined): t is InspectTopic {
    return !!t && !!this.asked && Math.abs(t.x - this.asked.x) < 0.5 && Math.abs(t.y - this.asked.y) < 0.5
  }

  /** Clicks select again; the renderer stops reading. */
  end() {
    if (!this.on) return
    this.on = false
    this.point = this.asked = null
    this.#setSelect(true)
    void this.#send({ x: null }).catch(() => {})
  }
}

export const readout = new PixelReadout(
  async (args) => {
    const { native } = await import('../state/native.svelte')
    return native.cmd('view.inspect', args, { touch: false })
  },
  (select) => {
    void import('../state/native.svelte').then(({ native }) =>
      import('../state/app.svelte').then(({ app }) =>
        // off: what the setting says, and a Ctrl+click whatever it says; on: no click selects
        native.cmd('view.set', { select: select && app.settings.view.select, selectCtrl: select }, { touch: false }).catch(() => {}),
      ),
    )
  },
)
