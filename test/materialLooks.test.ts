// One-click looks in the Material tab: what each sends, and which one a surface shows.

import { describe, expect, it } from 'vitest'
import { LOOKS, LOOK_KEYS, lookOf, lookValues } from '../src/lib/materialLooks'

const look = (key: string) => LOOKS.find((l) => l.key === key)!

describe('material looks', () => {
  it("sends every value a look sets, and null for another look's, so Glass's opacity does not stay", () => {
    const matte = lookValues(look('matte'))
    expect(Object.keys(matte).sort()).toEqual([...LOOK_KEYS].sort())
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
