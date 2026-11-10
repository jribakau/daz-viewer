// Looks (View › Look): creative grades over the Image sliders, chosen by eye rather than measured.
// The built-in ones in four groups, the person's own kept in the settings (looks). A look moves the
// sliders' grade rather than replacing it, at a strength; the renderer puts the two together
// (fv_lighting.cpp grade), and `flattenLook` here is the same sum, for saving the picture's grade as
// a look of its own.

import { identityLook, type ImageLook, type RasterOptions } from './options'
import type { Rgb } from './color'

export type LookGroup = 'Film' | 'Footage' | 'Mood' | 'Stylised' | 'Mono'
export const LOOK_GROUPS: LookGroup[] = ['Film', 'Footage', 'Mood', 'Stylised', 'Mono']

export interface LookPreset {
  look: ImageLook
  group: LookGroup
  /** What it does, for the chip's tooltip. */
  title: string
}

const look = (id: string, name: string, values: Partial<ImageLook>): ImageLook => ({ ...identityLook, ...values, id, name })

/** A red filter's weights for black and white: skin glows, a blue sky goes dark. */
const RED_FILTER: Rgb = [0.85, 0.25, -0.1]

export const IMAGE_LOOKS: LookPreset[] = [
  // ---- film
  {
    group: 'Film',
    title: "A portrait negative's: soft contrast, warm highlights, lifted blacks and a fine grain",
    look: look('warm-film', 'Warm film', { warmth: 12, contrast: 0.95, saturation: 0.95, vibrance: 0.15, lift: [0.035, 0.025, 0.02], gain: [1.02, 1, 0.96], grain: 0.15 }),
  },
  {
    group: 'Film',
    title: 'A print left in the sun: milky green-cyan blacks, muted colour, warm paper',
    look: look('faded', 'Faded print', { contrast: 0.85, saturation: 0.75, lift: [0.06, 0.08, 0.07], gamma: [1, 1.02, 1], gain: [1, 0.98, 0.94], vignette: 0.1, grain: 0.2 }),
  },
  {
    group: 'Film',
    title: 'A slide projected: deep blacks, rich colour, cool shadows',
    look: look('slide', 'Slide film', { contrast: 1.25, saturation: 1.25, vibrance: 0.1, highlights: -0.05, lift: [-0.02, -0.02, -0.01], gain: [1.02, 1, 1], shadowTint: [0.94, 0.98, 1.08], grain: 0.1 }),
  },
  {
    group: 'Film',
    title: 'The silver left in: little colour, hard contrast, metallic highlights',
    look: look('bleach', 'Bleach bypass', { contrast: 1.35, saturation: 0.45, shadows: -0.1, highlights: 0.05, lift: [-0.01, -0.01, -0.01], gain: [1, 1, 1.02], vignette: 0.15, grain: 0.2 }),
  },
  {
    group: 'Film',
    title: 'Slide film in negative chemistry: yellow-green highlights, blue shadows, loud colour',
    look: look('cross', 'Cross-processed', { contrast: 1.2, saturation: 1.2, lift: [0, 0.02, 0.07], gamma: [1, 1.08, 0.92], gain: [1.03, 1.04, 0.88], shadowTint: [0.9, 1, 1.12], grain: 0.15 }),
  },
  // ---- footage: a cheap camera's picture, its lens and its sensor with the grade
  {
    group: 'Footage',
    title: 'A chest camera: a fisheye that bows every line, blown lights, noisy shadows, flat greenish colour',
    look: look('bodycam', 'Bodycam', { bend: 0.55, fringe: 0.5, clip: 0.85, noise: 0.35, contrast: 1.1, saturation: 0.82, gain: [0.98, 1.02, 0.96], lift: [0.012, 0.018, 0.012], vignette: 0.3 }),
  },
  {
    group: 'Footage',
    title: "A phone's snapshot: a wide lens, punchy colour, highlights that clip, noise where it is dark",
    look: look('phone', 'Phone snapshot', { bend: 0.12, fringe: 0.15, clip: 0.6, noise: 0.25, contrast: 1.08, saturation: 1.08, vibrance: 0.15, vignette: 0.08 }),
  },
  {
    group: 'Footage',
    title: 'A home video camera: hot whites, soft warm colour, coloured edges, milky blacks',
    look: look('camcorder', 'Camcorder', { bend: 0.08, fringe: 0.45, clip: 0.9, noise: 0.3, warmth: 8, contrast: 0.95, saturation: 1.12, lift: [0.03, 0.03, 0.04], vignette: 0.12 }),
  },
  {
    group: 'Footage',
    title: 'A security camera: a wide bent view, heavy noise, washed-out colour, whites burned flat',
    look: look('cctv', 'CCTV', { bend: 0.35, fringe: 0.35, clip: 1, noise: 0.6, warmth: -10, contrast: 1.2, saturation: 0.45, lift: [0.03, 0.04, 0.03], vignette: 0.2 }),
  },
  // ---- mood
  {
    group: 'Mood',
    title: 'Late sun: warm light, glowing highlights, a soft dark edge',
    look: look('golden', 'Golden hour', { warmth: 30, contrast: 1.05, saturation: 1.1, vibrance: 0.2, lift: [0.02, 0.01, 0], gain: [1.05, 1, 0.9], highlightTint: [1.06, 1, 0.9], vignette: 0.15 }),
  },
  {
    group: 'Mood',
    title: 'Complementary colours, as films grade them: teal shadows and background, warm skin',
    look: look('teal-orange', 'Teal & orange', { contrast: 1.12, saturation: 1.1, vibrance: 0.1, lift: [0, 0.025, 0.035], shadowTint: [0.85, 1.02, 1.12], highlightTint: [1.08, 1, 0.88] }),
  },
  {
    group: 'Mood',
    title: 'Day for night: blue, dim and quiet, most of the colour gone',
    look: look('moonlight', 'Moonlight', { warmth: -45, contrast: 1.1, saturation: 0.55, midtones: -0.15, highlights: -0.1, lift: [0, 0.01, 0.03], gamma: [0.85, 0.9, 1], gain: [0.85, 0.95, 1.1], vignette: 0.25, grain: 0.1 }),
  },
  {
    group: 'Mood',
    title: 'Overcast north: cool, pale and soft',
    look: look('nordic', 'Nordic', { warmth: -15, contrast: 0.92, saturation: 0.7, highlights: 0.04, lift: [0.03, 0.035, 0.045], gain: [0.97, 1, 1.02] }),
  },
  // ---- stylised
  {
    group: 'Stylised',
    title: 'Neon night: magenta shadows, cyan highlights, the colour turned up',
    look: look('synthwave', 'Synthwave', { contrast: 1.2, saturation: 1.35, vibrance: 0.2, lift: [0.06, 0, 0.08], shadowTint: [1.15, 0.8, 1.2], highlightTint: [0.85, 1.05, 1.15], vignette: 0.3 }),
  },
  {
    group: 'Stylised',
    title: 'An airy photo: lavender blacks, light soft colour, mint highlights',
    look: look('pastel', 'Pastel dream', { contrast: 0.75, saturation: 0.8, highlights: -0.05, lift: [0.12, 0.1, 0.13], gamma: [1.1, 1.1, 1.1], shadowTint: [1.05, 0.97, 1.05], highlightTint: [1, 1.03, 1] }),
  },
  {
    group: 'Stylised',
    title: 'As print: loud colour in a few flat steps',
    look: look('comic', 'Comic pop', { contrast: 1.3, saturation: 1.5, vibrance: 0.3, lift: [-0.04, -0.04, -0.04], posterize: 6, posterizeMix: 0.8 }),
  },
  // ---- black and white
  {
    group: 'Mono',
    title: 'Black and white through a red filter: skin glows, skies go dark; hard contrast, heavy grain',
    look: look('noir', 'Noir', { mono: 1, monoMix: RED_FILTER, contrast: 1.35, shadows: -0.15, lift: [-0.03, -0.03, -0.03], vignette: 0.35, grain: 0.3 }),
  },
  {
    group: 'Mono',
    title: 'Soft, even black and white, as a fine-grain film',
    look: look('silver', 'Silver', { mono: 1, monoMix: [0.3, 0.6, 0.1], contrast: 1.05, lift: [0.015, 0.015, 0.015], gain: [1, 1, 1.01], grain: 0.15 }),
  },
  {
    group: 'Mono',
    title: "Brown-toned black and white, an old print's",
    look: look('sepia', 'Sepia', { mono: 1, monoMix: [0.4, 0.5, 0.1], contrast: 0.95, lift: [0.06, 0.035, 0], gain: [1, 0.9, 0.72], vignette: 0.25, grain: 0.2 }),
  },
  {
    group: 'Mono',
    title: "Prussian blue on white, a sun print's",
    look: look('cyanotype', 'Cyanotype', { mono: 1, monoMix: [0.25, 0.6, 0.15], contrast: 1.1, lift: [0, 0.04, 0.12], gain: [0.75, 0.92, 1.05], grain: 0.1 }),
  },
]

// ---- reading what was stored

// the renderer's ranges (fv_lighting.cpp patchLook): a value out of them is clamped there too
const RANGES: Record<Exclude<keyof ImageLook, 'id' | 'name'>, [number, number]> = {
  warmth: [-300, 300],
  tint: [-0.03, 0.03],
  contrast: [0, 2],
  saturation: [0, 2],
  vibrance: [-1, 1],
  vignette: [-1, 1],
  shadows: [-1, 1],
  midtones: [-1, 1],
  highlights: [-1, 1],
  lift: [-0.5, 0.5],
  gamma: [0.2, 5],
  gain: [0, 2],
  shadowTint: [0, 2],
  highlightTint: [0, 2],
  splitBalance: [-0.5, 0.5],
  mono: [0, 1],
  monoMix: [-2, 2],
  posterize: [0, 64],
  posterizeMix: [0, 1],
  grain: [0, 1],
  bend: [0, 1],
  fringe: [0, 1],
  clip: [0, 1],
  noise: [0, 1],
}

const clamp = (v: number, [lo, hi]: [number, number]) => Math.min(hi, Math.max(lo, v))
const finite = (v: unknown): v is number => typeof v === 'number' && Number.isFinite(v)

/**
 * A look from a settings or scene file, or null when it isn't one: what it lacks takes the
 * identity, what is out of range is clamped, so the renderer never refuses the lighting for it.
 */
export function readLook(v: unknown): ImageLook | null {
  if (!v || typeof v !== 'object' || Array.isArray(v)) return null
  const o = v as Record<string, unknown>
  if (typeof o.id !== 'string' || typeof o.name !== 'string') return null
  const out: Record<string, unknown> = { id: o.id, name: o.name }
  for (const [k, range] of Object.entries(RANGES) as [keyof typeof RANGES, [number, number]][]) {
    const x = o[k]
    const identity = identityLook[k]
    if (Array.isArray(identity))
      out[k] = Array.isArray(x) && x.length === 3 && x.every(finite) ? [clamp(x[0], range), clamp(x[1], range), clamp(x[2], range)] : [...identity]
    else out[k] = finite(x) ? clamp(x, range) : identity
  }
  return out as unknown as ImageLook
}

/** Whether two looks grade alike (their names and ids too). */
export function sameLook(a: ImageLook | null | undefined, b: ImageLook | null | undefined): boolean {
  if (!a || !b) return !a && !b
  return (Object.keys(identityLook) as (keyof ImageLook)[]).every((k) => {
    const x = a[k]
    const y = b[k]
    return Array.isArray(x) && Array.isArray(y) ? x.every((v, i) => v === y[i]) : x === y
  })
}

// ---- the picture's grade as one look

/** The white balance the sliders are neutral at, kelvin (defaultRaster's). */
const NEUTRAL_WB = 6500

type Grading = Pick<RasterOptions, 'whiteBalance' | 'tint' | 'contrast' | 'saturation' | 'vignette' | 'look' | 'lookStrength'>

/**
 * The sliders and the look over them as one look, at full strength over neutral sliders: the sum the
 * renderer makes of them (fv_lighting.cpp grade), so that look on neutral sliders grades the
 * picture as it is now (within the renderer's ranges).
 */
export function flattenLook(R: Grading, id: string, name: string): ImageLook {
  const k = R.look ?? identityLook
  const a = R.look ? R.lookStrength : 0
  const by = (identity: number, v: number) => identity + (v - identity) * a
  const by3 = (identity: Rgb, v: Rgb): Rgb => [by(identity[0], v[0]), by(identity[1], v[1]), by(identity[2], v[2])]
  return readLook({
    id,
    name,
    // the white balance in mireds: neutral sliders' plus this is the sliders' with the look's
    warmth: 1e6 / NEUTRAL_WB - (1e6 / R.whiteBalance - a * k.warmth),
    tint: R.tint + a * k.tint,
    contrast: R.contrast * by(1, k.contrast),
    saturation: R.saturation * by(1, k.saturation),
    vignette: R.vignette + a * k.vignette,
    vibrance: a * k.vibrance,
    shadows: a * k.shadows,
    midtones: a * k.midtones,
    highlights: a * k.highlights,
    lift: by3(identityLook.lift, k.lift),
    gamma: by3(identityLook.gamma, k.gamma),
    gain: by3(identityLook.gain, k.gain),
    shadowTint: by3(identityLook.shadowTint, k.shadowTint),
    highlightTint: by3(identityLook.highlightTint, k.highlightTint),
    splitBalance: k.splitBalance,
    mono: a * k.mono,
    monoMix: k.monoMix,
    posterize: k.posterize,
    // with no steps to take, the identity's
    posterizeMix: k.posterize >= 2 ? a * k.posterizeMix : identityLook.posterizeMix,
    grain: a * k.grain,
    bend: a * k.bend,
    fringe: a * k.fringe,
    clip: a * k.clip,
    noise: a * k.noise,
  })!
}

/** The sliders a look of the picture's whole grade goes over: neutral. */
export const NEUTRAL_SLIDERS = { whiteBalance: NEUTRAL_WB, tint: 0, contrast: 1, saturation: 1, vignette: 0 } as const

/** A built-in look by id, or one of the person's from `saved`. */
export function findLook(id: string, saved: ImageLook[]): ImageLook | null {
  return IMAGE_LOOKS.find((p) => p.look.id === id)?.look ?? saved.find((l) => l.id === id) ?? null
}
