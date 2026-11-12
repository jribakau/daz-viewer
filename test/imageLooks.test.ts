// Looks (src/lib/imageLooks.ts): the built-in ones are valid for the renderer, a stored one is read
// safely, a look is the Image sliders' values (put on, saved and recognised), and a look over the
// sliders at a strength (a file from before) folds into them with the picture kept.

import { describe, expect, it } from 'vitest'
import { IMAGE_LOOKS, LOOK_GROUPS, NO_LOOK, findLook, foldLook, gradeLook, isLookOn, lookOfPicture, lookValues, previewLook, readGrade, readLook, sameLook } from '../src/lib/imageLooks'
import { defaultRaster, identityGrade, identityLook, type ImageLook } from '../src/lib/options'

/** What the renderer grades by: its sliders and a look over them at a strength. */
interface Grading {
  whiteBalance: number
  tint: number
  contrast: number
  saturation: number
  vignette: number
  look: ImageLook | null
  lookStrength: number
}

/** The raster's sliders as the app sends them: its grade as the look, at 1. */
const sent = (R: Pick<Grading, 'whiteBalance' | 'tint' | 'contrast' | 'saturation' | 'vignette'> & { grade: typeof identityGrade }): Grading => ({
  whiteBalance: R.whiteBalance,
  tint: R.tint,
  contrast: R.contrast,
  saturation: R.saturation,
  vignette: R.vignette,
  look: gradeLook(R.grade),
  lookStrength: 1,
})

/** The renderer's sum of the sliders and the look (fv_lighting.cpp grade), before its clamps. */
function grade(R: Grading) {
  const k = R.look ?? identityLook
  const a = R.look ? R.lookStrength : 0
  const by = (id: number, v: number) => id + (v - id) * a
  return {
    mired: 1e6 / R.whiteBalance - a * k.warmth,
    tint: R.tint + a * k.tint,
    contrast: R.contrast * by(1, k.contrast),
    saturation: R.saturation * by(1, k.saturation),
    vignette: R.vignette + a * k.vignette,
    vibrance: a * k.vibrance,
    lift: k.lift.map((v) => by(0, v)),
    gain: k.gain.map((v) => by(1, v)),
    gamma: k.gamma.map((v) => by(1, v)),
    shadowTint: k.shadowTint.map((v) => by(1, v)),
    mono: a * k.mono,
    // what posterising takes: nothing without its steps
    posterizeMix: k.posterize >= 2 ? a * k.posterizeMix : 0,
    grain: a * k.grain,
    bend: a * k.bend,
    fringe: a * k.fringe,
    clip: a * k.clip,
    noise: a * k.noise,
  }
}

function expectSameGrade(a: ReturnType<typeof grade>, b: ReturnType<typeof grade>) {
  for (const [k, v] of Object.entries(a)) {
    const w = b[k as keyof typeof b]
    if (Array.isArray(v)) (v as number[]).forEach((x, i) => expect(x, `${k}[${i}]`).toBeCloseTo((w as number[])[i], 9))
    else expect(v, k).toBeCloseTo(w as number, 9)
  }
}

describe('the built-in looks', () => {
  it('are each in a group, with a name, a tooltip and an id of their own', () => {
    const ids = IMAGE_LOOKS.map((p) => p.look.id)
    expect(new Set(ids).size).toBe(ids.length)
    for (const p of IMAGE_LOOKS) {
      expect(LOOK_GROUPS).toContain(p.group)
      expect(p.look.name.trim()).not.toBe('')
      expect(p.title.trim()).not.toBe('')
    }
    for (const g of LOOK_GROUPS) expect(IMAGE_LOOKS.some((p) => p.group === g), g).toBe(true)
  })

  it('are within the ranges the renderer takes, so none is clamped', () => {
    for (const p of IMAGE_LOOKS) expect(sameLook(readLook(p.look), p.look), p.look.id).toBe(true)
  })

  it('each change the picture', () => {
    for (const p of IMAGE_LOOKS) expect(sameLook({ ...p.look, id: '', name: '' }, identityLook), p.look.id).toBe(false)
  })

  it('are found by id, before the saved ones', () => {
    const mine = { ...identityLook, id: 'mine-1', name: 'Mine' }
    expect(findLook('noir', [mine])?.name).toBe('Noir')
    expect(findLook('mine-1', [mine])).toBe(mine)
    expect(findLook('gone', [mine])).toBeNull()
  })
})

describe('a stored look', () => {
  it('takes the identity for what it lacks and clamps what is out of range', () => {
    const l = readLook({ id: 'x', name: 'X', contrast: 9, lift: [0.1, -2, 0.2], grain: 'lots', gamma: [1, 2] })!
    expect(l.contrast).toBe(2)
    expect(l.lift).toEqual([0.1, -0.5, 0.2])
    expect(l.grain).toBe(0)
    expect(l.gamma).toEqual([1, 1, 1])
    expect(l.monoMix).toEqual(identityLook.monoMix)
    // the identity's arrays are copies, not the identity's own
    expect(l.gamma).not.toBe(identityLook.gamma)
  })

  it('is no look without an id and a name', () => {
    expect(readLook(null)).toBeNull()
    expect(readLook({ name: 'X' })).toBeNull()
    expect(readLook([1, 2, 3])).toBeNull()
  })
})

describe('a look as the sliders', () => {
  const camera = { whiteBalance: 4800, tint: 0.006 }

  it('grades as it did over neutral sliders when put on them, white balance and tint kept', () => {
    for (const p of IMAGE_LOOKS) {
      const R = { ...camera, ...lookValues(p.look) }
      expectSameGrade(grade(sent(R)), grade({ ...camera, contrast: 1, saturation: 1, vignette: 0, look: p.look, lookStrength: 1 }))
    }
  })

  it('is recognised on the sliders, and only its own', () => {
    for (const p of IMAGE_LOOKS) {
      const R = lookValues(p.look)
      expect(isLookOn(R, p.look), p.look.id).toBe(true)
      expect(IMAGE_LOOKS.filter((q) => isLookOn(R, q.look)).map((q) => q.look.id)).toEqual([p.look.id])
    }
    // after a trip through the renderer's floats
    const noir = IMAGE_LOOKS.find((p) => p.look.id === 'noir')!.look
    expect(isLookOn({ ...lookValues(noir), contrast: Math.fround(noir.contrast) }, noir)).toBe(true)
    expect(isLookOn({ ...lookValues(noir), contrast: noir.contrast + 0.01 }, noir)).toBe(false)
  })

  it('is saved as the sliders are, and puts them back', () => {
    for (const p of IMAGE_LOOKS) {
      const saved = lookOfPicture(lookValues(p.look), 'mine', 'Mine')
      expect(sameLook(readLook(saved), saved)).toBe(true)
      expect(lookValues(saved)).toEqual(lookValues(p.look))
    }
  })

  it('none is neutral sliders and nothing sent', () => {
    expect(NO_LOOK).toEqual({ contrast: defaultRaster.contrast, saturation: defaultRaster.saturation, vignette: defaultRaster.vignette, grade: defaultRaster.grade })
    expect(gradeLook(identityGrade)).toBeNull()
    expect(gradeLook({ ...identityGrade, grain: 0.1 })).toMatchObject({ grain: 0.1, contrast: 1, saturation: 1, vignette: 0, tint: 0 })
  })

  it('previews over the sliders as it would grade put on them', () => {
    const R = { ...camera, contrast: 1.2, saturation: 0.8, vignette: 0.1, grade: { ...identityGrade, grain: 0.5, warmth: 30 } }
    for (const p of IMAGE_LOOKS) {
      const shown = grade({ ...camera, contrast: R.contrast, saturation: R.saturation, vignette: R.vignette, look: previewLook(p.look, R), lookStrength: 1 })
      expectSameGrade(shown, grade(sent({ ...R, ...lookValues(p.look) })))
    }
  })
})

describe('a look over the sliders from before', () => {
  const sliders = { whiteBalance: 4800, tint: 0.006, contrast: 1.1, saturation: 0.9, vignette: 0.05 }

  it('folds into the sliders and the grade, the picture kept, at any strength', () => {
    for (const p of IMAGE_LOOKS)
      for (const strength of [1, 0.5, 0.2]) {
        const folded = foldLook(sliders, p.look, strength)
        expectSameGrade(grade(sent({ ...sliders, ...folded })), grade({ ...sliders, look: p.look, lookStrength: strength }))
      }
  })

  it('with none is the sliders as they are', () => {
    expect(foldLook(sliders, null, 1)).toEqual({ tint: 0.006, contrast: 1.1, saturation: 0.9, vignette: 0.05, grade: identityGrade })
  })

  it('reads a stored grade as a look is read', () => {
    expect(readGrade({ grain: 3, lift: [0.1, 0.1] })).toMatchObject({ grain: 1, lift: [0, 0, 0] })
    expect(readGrade('noir')).toEqual(identityGrade)
  })
})
