// OmniHair, DAZ's strand hair shader: its colour comes from melanin and a dye colour, as
// OmniHairBase.mdl mixes their absorptions, not from the diffuse channel.

import { describe, expect, it } from 'vitest'
import { norm, omniHairColor, parseDsonSurface, type Channel } from '../../src/lib/materials/parse/dson'

const channels = (entries: [string, unknown][]) => new Map<string, Channel>(entries.map(([k, value]) => [norm(k), { value, image: null }]))

describe('OmniHair', () => {
  it('reads Summer Style Wavy Long Bob\'s own melanin as the golden blonde DAZ renders', () => {
    const c = omniHairColor(channels([['Melanin', 0.4347826], ['Melanin Redness', 0.3157895], ['Diffuse Strength', 1], ['Hair Root Color', [1, 1, 1]], ['Hair Tip Color', [1, 1, 1]]]))!
    expect(c.r).toBeCloseTo(0.198, 2)
    expect(c.g).toBeCloseTo(0.115, 2)
    expect(c.b).toBeCloseTo(0.042, 2)
  })

  it('mixes a dye in by how little melanin there is: the Pink preset is pink, not dark', () => {
    const pink = omniHairColor(
      channels([['Melanin', 0.4421488], ['Melanin Redness', 0.7727273], ['Diffuse Strength', 1], ['Hair Root Color', [0.5058824, 0.01960785, 0.2392157]], ['Hair Tip Color', [0.5058824, 0.01960785, 0.2392157]]]),
    )!
    expect(pink.r).toBeGreaterThan(0.25)
    expect(pink.r).toBeGreaterThan(3 * pink.g)
    // no melanin: the dye alone
    const red = omniHairColor(channels([['Melanin', 0], ['Diffuse Strength', 1], ['Hair Root Color', [1, 0, 0]], ['Hair Tip Color', [1, 0, 0]]]))!
    expect(red.r).toBeCloseTo(1, 5)
    expect(red.g).toBeLessThan(0.05)
  })

  it('takes a Melanin Preset over the slider', () => {
    const black = omniHairColor(channels([['Melanin Presets', 6], ['Melanin', 0], ['Diffuse Strength', 1]]))!
    expect(black.r).toBeLessThan(0.05)
    const white = omniHairColor(channels([['Melanin Presets', 0], ['Melanin', 1], ['Diffuse Strength', 1]]))!
    expect(white.r).toBeCloseTo(1, 5)
  })

  it('makes a two-sided hair surface whatever the surface is called', () => {
    const s = parseDsonSurface('Fine', channels([['Melanin', 0.9], ['diffuse', [0.8, 0.8, 0.8]]]), () => null)
    expect(s.kind).toBe('hair')
    expect(s.twoSided).toBe(true)
    expect(s.base.color.r).toBeLessThan(0.2)
    expect(parseDsonSurface('Fine', channels([['diffuse', [0.8, 0.8, 0.8]]]), () => null).twoSided).toBe(false)
  })
})
