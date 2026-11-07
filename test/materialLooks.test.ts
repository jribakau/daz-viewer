// One-click looks in the Material tab: what each sends, and which one a surface shows.

import { describe, expect, it } from 'vitest'
import { LOOKS, LOOK_KEYS, METALS, lookOf, lookValues, metalOf, metalValues } from '../src/lib/materialLooks'

const look = (key: string) => LOOKS.find((l) => l.key === key)!

describe('material looks', () => {
  it("sends every value a look sets, and null for another look's, so Glass's opacity does not stay", () => {
    const matte = lookValues(look('matte'))
    expect(Object.keys(matte).sort()).toEqual([...LOOK_KEYS, 'metal'].sort())
    expect(matte).toMatchObject({ roughness: 0.9, metalness: 0, clearcoat: 0, opacity: null, alphaMode: null })
    expect(lookValues(look('glass'))).toMatchObject({ opacity: 0.15, alphaMode: 'blend' })
  })

  it("gives Velvet a sheen, and takes it away with any other look", () => {
    expect(LOOK_KEYS).toContain('sheenColor')
    expect(LOOK_KEYS).toContain('sheenRoughness')
    expect(lookValues(look('velvet'))).toMatchObject({ sheenColor: '#cccccc', sheenRoughness: 0.35, roughness: 1 })
    expect(lookValues(look('matte'))).toMatchObject({ sheenColor: null, sheenRoughness: null })
    const velvet = look('velvet').values
    expect(lookOf(velvet, Object.keys(velvet))).toBe('velvet')
    // the sheen taken off by hand: no longer Velvet
    expect(lookOf({ ...velvet, sheenColor: null }, Object.keys(velvet).filter((k) => k !== 'sheenColor'))).toBeNull()
  })

  it('knows a look by its edited values, and none when they were changed since', () => {
    const glossy = look('glossy').values
    const edited = Object.keys(glossy)
    expect(lookOf(glossy, edited)).toBe('glossy')
    expect(lookOf({ ...glossy, roughness: 0.6 }, edited)).toBeNull()
    expect(lookOf(glossy, [])).toBeNull()
    expect(lookOf({ ...glossy, opacity: 0.5 }, [...edited, 'opacity'])).toBeNull()
    expect(new Set(LOOKS.map((l) => l.key)).size).toBe(LOOKS.length)
  })
})

describe('named metals', () => {
  it("are the renderer's, with the colours its table measures (figure/materials/metals.cpp)", () => {
    expect(METALS.map((m) => m.key)).toEqual(['gold', 'silver', 'copper', 'brass', 'aluminium', 'chrome', 'iron', 'titanium'])
    expect(Object.fromEntries(METALS.map((m) => [m.key, m.color]))).toEqual({
      gold: '#ffdea3',
      silver: '#fefdfc',
      copper: '#f6cfbf',
      brass: '#f4e5ad',
      aluminium: '#f4f5f6',
      chrome: '#c4c5c4',
      iron: '#c0beba',
      titanium: '#cec8c2',
    })
  })

  it('Metal and Brushed keep the metal chosen, and every other look takes it off', () => {
    expect(lookValues(look('metal'))).not.toHaveProperty('metal')
    expect(lookValues(look('brushed'))).not.toHaveProperty('metal')
    for (const l of LOOKS.filter((l) => l.values.metalness !== 1)) expect(lookValues(l)).toMatchObject({ metal: null })
    // a metal chosen is still the Metal look
    const metal = { ...look('metal').values, metal: 'gold' }
    expect(lookOf(metal, Object.keys(metal))).toBe('metal')
  })

  it('a metal takes its own colour over an edited one, and none leaves the colour as it is', () => {
    expect(metalValues(METALS[0])).toEqual({ metal: 'gold', color: null })
    expect(metalValues(null)).toEqual({ metal: null })
  })

  it('the metal a surface is: an edit of one of ours', () => {
    expect(metalOf({ metal: 'copper' }, ['metal'])).toBe('copper')
    expect(metalOf({ metal: 'copper' }, [])).toBeNull()
    expect(metalOf({ metal: '' }, ['metal'])).toBeNull()
    expect(metalOf({ metal: 'unobtainium' }, ['metal'])).toBeNull()
    expect(metalOf({ metal: null }, ['metal'])).toBeNull()
  })
})
