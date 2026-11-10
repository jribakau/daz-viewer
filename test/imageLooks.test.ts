// Looks (src/lib/imageLooks.ts): the built-in ones are valid for the renderer, a stored one is read
// safely, and saving the picture's grade as a look keeps the picture: the look over neutral sliders
// grades as the sliders with the look over them did.

import { describe, expect, it } from 'vitest'
import { IMAGE_LOOKS, LOOK_GROUPS, NEUTRAL_SLIDERS, findLook, flattenLook, readLook, sameLook } from '../src/lib/imageLooks'
import { defaultRaster, identityLook, type ImageLook, type RasterOptions } from '../src/lib/options'

type Grading = Pick<RasterOptions, 'whiteBalance' | 'tint' | 'contrast' | 'saturation' | 'vignette' | 'look' | 'lookStrength'>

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

describe("saving the picture's grade", () => {
  const sliders: Grading = { whiteBalance: 4800, tint: 0.006, contrast: 1.1, saturation: 0.9, vignette: 0.05, look: null, lookStrength: 1 }

  it('over neutral sliders and no look is the identity', () => {
    const l = flattenLook(defaultRaster, 'a', 'A')
    expect(sameLook(l, { ...identityLook, id: 'a', name: 'A' })).toBe(true)
  })

  it('folds the sliders and the look at its strength into one look that grades the same', () => {
    for (const p of IMAGE_LOOKS)
      for (const strength of [1, 0.5, 0.2]) {
        const R: Grading = { ...sliders, look: p.look, lookStrength: strength }
        const saved = flattenLook(R, 'mine', 'Mine')
        expectSameGrade(grade({ ...NEUTRAL_SLIDERS, look: saved, lookStrength: 1 }), grade(R))
      }
  })

  it('keeps the sliders alone as a look', () => {
    const saved = flattenLook(sliders, 'mine', 'Mine')
    // 4800 K: the camera takes warmer light for white, so the picture is cooler than at 6500
    expect(saved.warmth).toBeCloseTo(1e6 / 6500 - 1e6 / 4800, 9)
    expect(saved.warmth).toBeLessThan(0)
    expect(saved.contrast).toBeCloseTo(1.1, 12)
    expectSameGrade(grade({ ...NEUTRAL_SLIDERS, look: saved, lookStrength: 1 }), grade(sliders))
  })

  it('is a look the renderer takes as it is', () => {
    const R: Grading = { ...sliders, look: IMAGE_LOOKS[0].look, lookStrength: 0.7 }
    const saved: ImageLook = flattenLook(R, 'mine', 'Mine')
    expect(sameLook(readLook(saved), saved)).toBe(true)
  })
})
