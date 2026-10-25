// The Material tab's Eyes section: the library's eye presets a figure is offered, where its iris and
// sclera colours go (from the renderer's flags on each surface), and what the eyes on now are called.

import { describe, expect, it } from 'vitest'
import { buildLibrary, type LibraryFile } from '../src/lib/libraryProducts'
import { countTiles, currentEyes, eyePresets, eyeTargets, filterEyes, relKey } from '../src/lib/eyes'
import { searchTerms } from '../src/lib/libraryText'
import type { EyesState, MaterialItem, MaterialValues } from '../src/lib/native/materials'

function file(rel: string, meta?: LibraryFile['meta'], dufType?: string, thumb: string | null = null): LibraryFile {
  return { rel, name: rel.split('/').pop()!.replace(/\.duf$/i, ''), meta, dufType, source: 'installed', thumb, pkg: null }
}
const eyePreset = (rel: string, compat: string[], product: string) =>
  file(rel, { contentType: 'Preset/Materials/MDL', categories: ['/Default/Materials/Iray/Eyes/Eye Colors'], compatibilities: compat, product }, undefined, `thumb:${rel}`)

const ADDY = 'People/Genesis 9/Characters/Addy Florence/Materials'
const library = buildLibrary([
  eyePreset(`${ADDY}/Addy Florence Eyes Blue.duf`, ['/Genesis 9/Base'], 'Addy Florence for Genesis 9'),
  eyePreset(`${ADDY}/Addy Florence Eyes Brown.duf`, ['/Genesis 9/Base'], 'Addy Florence for Genesis 9'),
  eyePreset(`${ADDY}/Addy Florence Eyes Hazel.duf`, ['/Genesis 9/Base'], 'Addy Florence for Genesis 9'),
  eyePreset('People/Genesis 8 Female/Characters/Rachael/Materials/Rachael Eyes Brown.duf', ['/Genesis 8/Female'], 'Rachael for Genesis 8 Female'),
  file('Eye Packs/Iris Pack/Eyes Green.duf', undefined, 'preset_material'),
  file('People/Genesis 9/Characters/Addy Florence/Materials/Addy Florence Skin.duf', { contentType: 'Preset/Materials/MDL', categories: ['/Default/Materials/Iray/Skin'], compatibilities: ['/Genesis 9/Base'], product: 'Addy Florence for Genesis 9' }),
])
const names = (groups: { tiles: { name: string }[] }[]) => groups.flatMap((g) => g.tiles.map((t) => t.name))

describe('eyePresets', () => {
  it("offers a Genesis 9 figure its own generation's presets, and those that name no figure apart", () => {
    const { fitting, unmarked } = eyePresets(library.products, { gen: 'g9', gender: 'female' })
    expect(fitting.map((g) => g.product)).toEqual(['Addy Florence for Genesis 9'])
    expect(names(fitting)).toEqual(['Addy Florence Eyes Blue', 'Addy Florence Eyes Brown', 'Addy Florence Eyes Hazel'])
    expect(fitting[0].tiles.every((t) => t.marked)).toBe(true)
    expect(names(unmarked)).toEqual(['Eyes Green'])
    expect(unmarked[0].tiles[0].marked).toBe(false)
    expect(fitting[0].tiles[0]).toMatchObject({ rel: `${ADDY}/Addy Florence Eyes Blue.duf`, thumb: `thumb:${ADDY}/Addy Florence Eyes Blue.duf` })
  })

  it('offers Genesis 8 its own and not Genesis 9 presets', () => {
    expect(names(eyePresets(library.products, { gen: 'g81', gender: 'female' }).fitting)).toEqual(['Rachael Eyes Brown'])
  })

  it('offers every preset when the figure is not known', () => {
    expect(countTiles(eyePresets(library.products, null).fitting)).toBe(4)
  })

  it('leaves out hidden products', () => {
    const { fitting } = eyePresets(library.products, { gen: 'g9' }, (p) => p.name.startsWith('Addy'))
    expect(fitting).toEqual([])
  })

  it('searches the names of the preset and its product', () => {
    const { fitting, unmarked } = eyePresets(library.products, { gen: 'g9' })
    expect(names(filterEyes(fitting, searchTerms('blue')))).toEqual(['Addy Florence Eyes Blue'])
    expect(names(filterEyes(fitting, searchTerms('florence  hazel')))).toEqual(['Addy Florence Eyes Hazel'])
    expect(filterEyes(fitting, searchTerms('violet'))).toEqual([])
    expect(names(filterEyes(unmarked, searchTerms('iris')))).toEqual(['Eyes Green'])
    expect(filterEyes(fitting, [])).toBe(fitting)
  })
})

const values = (extra: Partial<MaterialValues> = {}): MaterialValues => ({
  color: '#ffffff',
  roughness: 0.5,
  metalness: 0,
  opacity: 1,
  alphaMode: 'opaque',
  doubleSided: false,
  specular: 0.5,
  clearcoat: 0,
  clearcoatRoughness: 0,
  emissive: '#000000',
  emissiveIntensity: 0,
  ...extra,
})
const surface = (name: string, kind: string, eye?: MaterialItem['eye']): MaterialItem => ({ name, kind, shader: 'iray', meshes: [0], textures: [], values: values(), edited: [], ...(eye ? { eye } : {}) })

describe('eyeTargets', () => {
  it('on Genesis 9 sends the iris and the white to both shared eye surfaces, baked', () => {
    const items = {
      'm:1': surface('Eye Right', 'eye', { iris: true, sclera: true, baked: true }),
      'm:2': surface('Eye Left', 'eye', { iris: true, sclera: true, baked: true }),
      'm:3': surface('Eye Moisture Left', 'cornea', { iris: false, sclera: false, baked: false }),
      'm:4': surface('Skin', 'skin'),
    }
    expect(eyeTargets(items)).toEqual({ iris: ['m:2', 'm:1'], sclera: ['m:2', 'm:1'], irisBaked: true, scleraBaked: true, shared: true })
  })

  it('on Genesis 8 sends the iris to Irises (baked) and the white to Sclera (live)', () => {
    const items = {
      'm:1': surface('Irises', 'eye', { iris: true, sclera: false, baked: true }),
      'm:2': surface('Pupils', 'eye', { iris: false, sclera: false, baked: false }),
      'm:3': surface('Sclera', 'eye', { iris: false, sclera: true, baked: false }),
      'm:4': surface('Cornea', 'cornea', { iris: false, sclera: false, baked: false }),
      'm:5': surface('EyeMoisture', 'cornea'),
    }
    expect(eyeTargets(items)).toEqual({ iris: ['m:1'], sclera: ['m:3'], irisBaked: true, scleraBaked: false, shared: false })
  })

  it('goes by the flags, not the names', () => {
    expect(eyeTargets({ 'm:1': surface('Irises', 'eye') })).toEqual({ iris: [], sclera: [], irisBaked: false, scleraBaked: false, shared: false })
  })
})

describe('currentEyes', () => {
  const lookup = (key: string) => library.byRel.get(key)
  const state = (s: Partial<EyesState>): EyesState => ({ rel: null, preset: null, own: [], ready: true, surfaces: ['m:1'], ...s })

  it('names a chosen preset, matching across backslashes and case', () => {
    const now = currentEyes(state({ rel: 'PEOPLE\\Genesis 9\\Characters\\Addy Florence\\Materials\\Addy Florence Eyes Brown.duf' }), lookup)
    expect(now).toMatchObject({ own: false, name: 'Addy Florence Eyes Brown', product: 'Addy Florence for Genesis 9', thumb: `thumb:${ADDY}/Addy Florence Eyes Brown.duf` })
    expect(relKey(now.rel!)).toBe(relKey(`${ADDY}/Addy Florence Eyes Brown.duf`))
  })

  it('names a preset the library does not have by its file', () => {
    expect(currentEyes(state({ rel: 'Somewhere/Odd Eyes.duf' }), lookup)).toMatchObject({ own: false, name: 'Odd Eyes', thumb: null, product: null })
  })

  it("is the character's own, pictured by the first add-on preset that is eyes", () => {
    const now = currentEyes(state({ own: [`${ADDY}/Addy Florence Skin.duf`, `${ADDY}/addy florence eyes hazel.duf`] }), lookup)
    expect(now).toMatchObject({ own: true, name: "Character's own", rel: null, thumb: `thumb:${ADDY}/Addy Florence Eyes Hazel.duf` })
    expect(currentEyes(undefined, lookup)).toMatchObject({ own: true, thumb: null })
  })

  it('names eyes a mixed preset set', () => {
    expect(currentEyes(state({ preset: `${ADDY}/Addy Florence Eyes Blue.duf` }), lookup)).toMatchObject({ own: false, name: 'Addy Florence Eyes Blue' })
  })
})
