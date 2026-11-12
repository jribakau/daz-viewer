// Looks (View › Look): presets of the Image sliders, creative grades chosen by eye rather than
// measured. The built-in ones in groups, the person's own kept in the settings (looks). A look puts
// its values on the sliders (lookValues), contrast, saturation, vignette and the grade past them,
// and leaves the white balance and tint, the camera's; Save keeps the sliders as a look. The app
// sends the grade as the renderer's look over the sliders (gradeLook), at full strength.

import { identityGrade, identityLook, type Grade, type ImageLook, type RasterOptions } from './options'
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

// ---- a look as the Image sliders' values

/** The raster values a look sets: the basic sliders it has and the rest of the grade. */
export type LookValues = Pick<RasterOptions, 'contrast' | 'saturation' | 'vignette' | 'grade'>

/** No look: the sliders a look sets, as they are with none. White balance and tint aren't a look's. */
export const NO_LOOK: LookValues = { contrast: 1, saturation: 1, vignette: 0, grade: identityGrade }

/** A look's grade past the basic sliders. */
export function gradeOf(l: ImageLook): Grade {
  const { id: _id, name: _name, tint: _tint, contrast: _contrast, saturation: _saturation, vignette: _vignette, ...grade } = l
  return grade
}

/** A stored grade (a settings or scene file's): as readLook reads a look, the identity for what it lacks. */
export function readGrade(v: unknown): Grade {
  const o = v && typeof v === 'object' && !Array.isArray(v) ? (v as Record<string, unknown>) : {}
  return gradeOf(readLook({ ...o, id: '', name: '' })!)
}

/** The Image sliders a look puts on. */
export function lookValues(l: ImageLook): LookValues {
  return { contrast: l.contrast, saturation: l.saturation, vignette: l.vignette, grade: gradeOf(l) }
}

/** The picture's look as a preset of its own: the sliders a look sets, as they are now. */
export function lookOfPicture(R: LookValues, id: string, name: string): ImageLook {
  return readLook({ ...identityLook, ...R.grade, contrast: R.contrast, saturation: R.saturation, vignette: R.vignette, id, name })!
}

const near = (a: number, b: number) => Math.abs(a - b) <= 1e-4 * Math.max(1, Math.abs(a), Math.abs(b))

/** Whether the sliders are at a look's values, give or take what a trip through the renderer rounds. */
export function isLookOn(R: LookValues, l: ImageLook): boolean {
  if (!near(R.contrast, l.contrast) || !near(R.saturation, l.saturation) || !near(R.vignette, l.vignette)) return false
  return (Object.keys(identityGrade) as (keyof Grade)[]).every((k) => {
    const x = R.grade[k]
    const y = l[k]
    return Array.isArray(x) && Array.isArray(y) ? x.every((v, i) => near(v, y[i])) : near(x as number, y as number)
  })
}

/** Whether two grades are alike, exactly: a sync from the renderer keeps the panel's own while they are. */
export function sameGrade(a: Grade, b: Grade): boolean {
  return sameLook({ ...identityLook, ...a }, { ...identityLook, ...b })
}

/** Whether a grade does nothing. */
export const isIdentityGrade = (g: Grade) => sameGrade(g, identityGrade)

/**
 * The grade the renderer takes as its look over the sliders (protocol 39), at full strength: null with
 * none, so a picture with no grade sends what it sent before looks.
 */
export function gradeLook(grade: Grade): ImageLook | null {
  return isIdentityGrade(grade) ? null : { ...identityLook, ...grade, id: 'grade', name: 'Grade' }
}

/**
 * A look's chip under the pointer: the renderer shows a look in place of the grade on, over the
 * sliders as they are, so it gets the look's sliders against those (within its ranges).
 */
export function previewLook(l: ImageLook, R: LookValues): ImageLook {
  return readLook({
    ...l,
    tint: 0,
    contrast: R.contrast > 0 ? l.contrast / R.contrast : l.contrast,
    saturation: R.saturation > 0 ? l.saturation / R.saturation : l.saturation,
    vignette: l.vignette - R.vignette,
  })!
}

type Sliders = Pick<RasterOptions, 'tint' | 'contrast' | 'saturation' | 'vignette'>

/**
 * A look over the sliders at a strength (a file or a renderer from before looks were the sliders')
 * as the sliders and the grade alone: the sum the renderer makes of them (fv_lighting.cpp grade), so
 * the picture stays. Its warmth stays the grade's, on top of the white balance.
 */
export function foldLook(R: Sliders, look: ImageLook | null, strength: number): Sliders & { grade: Grade } {
  if (!look) return { tint: R.tint, contrast: R.contrast, saturation: R.saturation, vignette: R.vignette, grade: identityGrade }
  const k = look
  const a = strength
  const by = (identity: number, v: number) => identity + (v - identity) * a
  const by3 = (identity: Rgb, v: Rgb): Rgb => [by(identity[0], v[0]), by(identity[1], v[1]), by(identity[2], v[2])]
  const id = identityLook
  return {
    tint: R.tint + a * k.tint,
    contrast: R.contrast * by(1, k.contrast),
    saturation: R.saturation * by(1, k.saturation),
    vignette: R.vignette + a * k.vignette,
    grade: readGrade({
      warmth: a * k.warmth,
      vibrance: a * k.vibrance,
      shadows: a * k.shadows,
      midtones: a * k.midtones,
      highlights: a * k.highlights,
      lift: by3(id.lift, k.lift),
      gamma: by3(id.gamma, k.gamma),
      gain: by3(id.gain, k.gain),
      shadowTint: by3(id.shadowTint, k.shadowTint),
      highlightTint: by3(id.highlightTint, k.highlightTint),
      splitBalance: k.splitBalance,
      mono: a * k.mono,
      monoMix: k.monoMix,
      posterize: k.posterize,
      // with no steps to take, the identity's
      posterizeMix: k.posterize >= 2 ? a * k.posterizeMix : id.posterizeMix,
      grain: a * k.grain,
      bend: a * k.bend,
      fringe: a * k.fringe,
      clip: a * k.clip,
      noise: a * k.noise,
    }),
  }
}

/** A built-in look by id, or one of the person's from `saved`. */
export function findLook(id: string, saved: ImageLook[]): ImageLook | null {
  return IMAGE_LOOKS.find((p) => p.look.id === id)?.look ?? saved.find((l) => l.id === id) ?? null
}
