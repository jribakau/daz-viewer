// The Material tab's Skin section: the library's skin and makeup presets a figure is offered, which
// surfaces a skin tone and a makeup colour go to, and what the skin on now is called.

import { describe, expect, it } from 'vitest'
import { buildLibrary, type LibraryFile } from '../src/lib/libraryProducts'
import { countTiles } from '../src/lib/eyes'
import { currentChoice, isMakeupItem, isSkinItem, isTattooItem, makeupLabel, makeupPresets, makeupTargets, skinPresets, toneTargets } from '../src/lib/skin'
import type { MaterialItem } from '../src/lib/native/materials'

function file(rel: string, category: string, compat: string[]): LibraryFile {
  const name = rel.split('/').pop()!.replace(/\.duf$/i, '')
  return { rel, name, meta: { contentType: 'Preset/Materials/MDL', categories: [category], compatibilities: compat, product: 'Addy Florence for Genesis 9' }, source: 'installed', thumb: `thumb:${rel}`, pkg: null }
}
const ADDY = 'People/Genesis 9/Characters/Addy Florence/Materials'
const library = buildLibrary([
  file(`${ADDY}/Addy Florence Skin.duf`, '/Default/Materials/Iray/Skin', ['/Genesis 9/Base']),
  file(`${ADDY}/Addy Florence Makeup Red Lips.duf`, '/Default/Materials/Iray/Makeup', ['/Genesis 9/Base']),
  file(`${ADDY}/Addy Florence Eyes Blue.duf`, '/Default/Materials/Iray/Eyes/Eye Colors', ['/Genesis 9/Base']),
])
const names = (groups: { tiles: { name: string }[] }[]) => groups.flatMap((g) => g.tiles.map((t) => t.name))

describe('skin and makeup presets', () => {
  it('offers the skin presets and the makeup apart, and neither as eyes', () => {
    const fit = { gen: 'g9' as const, gender: 'female' as const }
    expect(names(skinPresets(library.products, fit).fitting)).toEqual(['Addy Florence Skin'])
    expect(names(makeupPresets(library.products, fit).fitting)).toEqual(['Addy Florence Makeup Red Lips'])
    expect(countTiles(skinPresets(library.products, { gen: 'g81', gender: 'female' }).fitting)).toBe(0)
    const items = library.products.flatMap((p) => p.items)
    expect(items.filter(isSkinItem).map((i) => i.name)).toEqual(['Addy Florence Skin'])
    expect(items.filter(isMakeupItem).map((i) => i.name)).toEqual(['Addy Florence Makeup Red Lips'])
    expect(isMakeupItem({ kind: 'skin', sub: 'Lips' })).toBe(true)
  })

  it('tells a tattoo from makeup and skin, which replace each other where tattoos stack', () => {
    expect(isTattooItem({ kind: 'skin', sub: 'Tattoos' })).toBe(true)
    expect(isTattooItem({ kind: 'skin', sub: 'Makeup' })).toBe(false)
    expect(isTattooItem({ kind: 'hair', sub: 'Tattoos' })).toBe(false)
    expect(isMakeupItem({ kind: 'skin', sub: 'Tattoos' })).toBe(false)
    expect(isSkinItem({ kind: 'skin', sub: 'Tattoos' })).toBe(false)
  })
})

describe('where a tone and a makeup colour go', () => {
  const item = (name: string, kind: string, makeup = false) => ({ name, kind, makeup: makeup ? { mapped: true } : undefined }) as unknown as MaterialItem
  const items: Record<string, MaterialItem> = {
    'm:0': item('Body', 'skin'),
    'm:1': item('Head', 'skin', true),
    'm:2': item('Lips', 'skin', true),
    'm:3': item('Fingernails', 'nails'),
    'm:4': item('Mouth', 'mouth'),
    'm:9': item('Shirt', 'skin'),
  }
  const skin = { surfaces: ['m:4', 'm:2', 'm:1', 'm:3', 'm:0'] }

  it("tones the character's skin, not its nails, mouth or what it wears", () => {
    expect(toneTargets(items, skin)).toEqual(['m:0', 'm:1', 'm:2'])
    expect(toneTargets(items, null)).toEqual([])
  })

  it('names the makeup by the part it is on', () => {
    expect(makeupTargets(items, skin)).toEqual(['m:1', 'm:2'])
    expect(['Head', 'Face', 'Lips', 'Upper Lip', 'Body'].map(makeupLabel)).toEqual(['Face', 'Face', 'Lips', 'Lips', 'Body'])
  })
})

describe('currentChoice', () => {
  const byRel = (key: string) => (key === 'skins/a.duf' ? ({ item: { name: 'Skin A', thumb: 'a.jpg' }, product: { name: 'Pack' } } as never) : undefined)

  it("names the chosen preset, else a preset that set it, else the character's own", () => {
    expect(currentChoice('Skins\\A.duf', null, byRel, "Character's own")).toMatchObject({ own: false, name: 'Skin A', thumb: 'a.jpg', product: 'Pack' })
    expect(currentChoice(null, 'Other/Mixed.duf', byRel, "Character's own")).toMatchObject({ own: false, name: 'Mixed', rel: 'Other/Mixed.duf' })
    expect(currentChoice(null, null, byRel, "Character's own")).toEqual({ own: true, name: "Character's own", thumb: null, product: null, rel: null })
  })
})
