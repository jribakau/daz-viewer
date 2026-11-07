import { describe, expect, it } from 'vitest'
import { LOOK_KEYS } from '../src/lib/materialLooks'
import { appliesOnRelease, isEdited, isFactor, isMixed, labelOf, resetOf, rowsOf, SHADER_LABELS, SURFACE_VALUES, surfaceGroup, titleOf, valuesReset, type ValueDef, type ValueKey } from '../src/lib/surfaceValues'
import type { MaterialItem, MaterialValues } from '../src/lib/native/materials'

const values = (over: Partial<MaterialValues> = {}): MaterialValues => ({
  color: '#ffffff',
  roughness: 0.5,
  metalness: 0,
  opacity: 1,
  alphaMode: 'opaque',
  doubleSided: false,
  specular: 0.5,
  clearcoat: 0,
  clearcoatRoughness: 0.1,
  emissive: '#000000',
  emissiveIntensity: 1,
  ...over,
})
const surface = (over: Partial<MaterialItem> = {}, v: Partial<MaterialValues> = {}): MaterialItem => ({ name: 'S', kind: 'other', shader: 'iray', meshes: [0], textures: [], values: values(v), edited: [], ...over })

const keysOf = (items: MaterialItem[], section: Parameters<typeof rowsOf>[1]) => rowsOf(items, section).map((d) => d.key)
const def = (key: ValueKey) => SURFACE_VALUES.find((d) => d.key === key) as ValueDef

describe('which rows a surface shows', () => {
  it('a plain prop has the rows that can matter on it', () => {
    expect(keysOf([surface()], 'surface')).toEqual(['color', 'roughness', 'metalness'])
    expect(keysOf([surface()], 'highlights')).toEqual(['specular', 'clearcoat', 'sheenColor'])
    expect(keysOf([surface()], 'opacity')).toEqual(['opacity', 'alphaMode', 'doubleSided'])
    expect(keysOf([surface()], 'glow')).toEqual(['emissive'])
  })

  it('sweat shows only where the renderer says the surface can take it', () => {
    expect(keysOf([surface({ kind: 'skin' }, { sweat: 0 })], 'surface')).toContain('sweat')
    expect(keysOf([surface({}, { sweat: null as never })], 'surface')).not.toContain('sweat')
    expect(keysOf([surface()], 'surface')).not.toContain('sweat')
  })

  it('a relief strength shows only where the surface has that map', () => {
    expect(keysOf([surface({}, { normalStrength: 1 })], 'surface')).toContain('normalStrength')
    expect(keysOf([surface({}, { bumpStrength: null as never })], 'surface')).not.toContain('bumpStrength')
  })

  it('a power shows only for a light that is on', () => {
    expect(keysOf([surface({}, { emissive: '#ff0000' })], 'glow')).toContain('emissiveIntensity')
    expect(keysOf([surface()], 'glow')).not.toContain('emissiveIntensity')
  })

  it('skin is no metal unless the file says so', () => {
    expect(keysOf([surface({ kind: 'skin' })], 'surface')).not.toContain('metalness')
    expect(keysOf([surface({ kind: 'skin' }, { metalness: 0.2 })], 'surface')).toContain('metalness')
  })

  it('strand hair loses what its fibre ignores', () => {
    const hair = surface({ kind: 'hair', fibre: true, ribbon: true })
    expect(keysOf([hair], 'surface')).not.toContain('metalness')
    // its colour is the Tint's
    expect(keysOf([hair], 'surface')).not.toContain('color')
    expect(keysOf([hair], 'highlights')).toEqual(['specular'])
    expect(keysOf([hair], 'opacity')).not.toContain('doubleSided')
    expect(keysOf([surface({ kind: 'hair' })], 'highlights')).toContain('clearcoat')
  })

  it('a surface looked straight through has no base colour to edit', () => {
    expect(keysOf([surface({ kind: 'cornea', colorUnused: true })], 'surface')).not.toContain('color')
  })

  it('the eye has no coat until one is given', () => {
    expect(keysOf([surface({ kind: 'cornea' })], 'highlights')).not.toContain('clearcoat')
    expect(keysOf([surface({ kind: 'eye' }, { clearcoat: 0.3 })], 'highlights')).toContain('clearcoat')
  })

  it('a pure metal has no specular to set, unless a map leaves parts of it unmetalled', () => {
    expect(keysOf([surface({}, { metalness: 1 })], 'highlights')).not.toContain('specular')
    expect(keysOf([surface({ mapped: ['metalness'] }, { metalness: 1 })], 'highlights')).toContain('specular')
  })

  it('the coat and sheen roughnesses follow their own values', () => {
    expect(keysOf([surface({}, { clearcoat: 0.2 })], 'highlights')).toContain('clearcoatRoughness')
    expect(keysOf([surface({}, { sheenColor: '#cccccc' })], 'highlights')).toContain('sheenRoughness')
  })

  it('opacity goes under an Opaque somebody chose, not under one the surface came with', () => {
    expect(keysOf([surface({ edited: ['alphaMode'] }, { alphaMode: 'opaque' })], 'opacity')).not.toContain('opacity')
    expect(keysOf([surface()], 'opacity')).toContain('opacity')
  })

  it('a row with an edit stays, so the edit can come off', () => {
    const hair = surface({ kind: 'hair', fibre: true, edited: ['metalness'] })
    expect(keysOf([hair], 'surface')).toContain('metalness')
  })

  it('a row shows when any surface edited together has it', () => {
    expect(keysOf([surface({ kind: 'skin' }), surface({ kind: 'skin' }, { normalStrength: 1 })], 'surface')).toContain('normalStrength')
  })
})

describe('what a value says', () => {
  it('names what the clearcoat values move', () => {
    expect(labelOf(def('clearcoat'), surface())).toBe('Clearcoat')
    expect(labelOf(def('clearcoat'), surface({ coatRole: 'coat' }))).toBe('Clearcoat')
    expect(labelOf(def('clearcoat'), surface({ coatRole: 'tight' }))).toBe('Sharp highlight')
    expect(labelOf(def('clearcoatRoughness'), surface({ coatRole: 'tight' }))).toBe('Sharp roughness')
  })

  it('marks a number over a map as a factor; colours say so in words', () => {
    const mapped = surface({ mapped: ['roughness', 'color', 'emissive'] })
    expect(isFactor(mapped, 'roughness')).toBe(true)
    expect(isFactor(mapped, 'specular')).toBe(false)
    expect(isFactor(mapped, 'color')).toBe(false)
    expect(isFactor(mapped, 'emissive')).toBe(false)
    expect(titleOf(def('roughness'), mapped, [mapped])).toContain('Multiplies the roughness map')
    expect(titleOf(def('color'), mapped, [mapped])).toContain('Tints the base map')
  })

  it('says when surfaces differ', () => {
    const a = surface({ name: 'Face' }, { roughness: 0.2 })
    const b = surface({ name: 'Arms' }, { roughness: 0.8 })
    expect(isMixed([a, b], 'roughness')).toBe(true)
    expect(isMixed([a, b], 'specular')).toBe(false)
    expect(isMixed([a, a], 'roughness')).toBe(false)
    expect(titleOf(def('roughness'), a, [a, b])).toContain("Face's value")
  })

  it('takes a small difference and a missing value as they are', () => {
    expect(isMixed([surface({}, { roughness: 0.2 }), surface({}, { roughness: 0.202 })], 'roughness')).toBe(false)
    expect(isMixed([surface({}, { sheenColor: null }), surface()], 'sheenColor')).toBe(false)
  })
})

describe('when a value goes', () => {
  it('a bump cooks only over a normal map, on any surface it goes to', () => {
    const both = surface({}, { normalStrength: 1, bumpStrength: 1 })
    const alone = surface({}, { bumpStrength: 1 })
    expect(appliesOnRelease('bumpStrength', [both])).toBe(true)
    expect(appliesOnRelease('bumpStrength', [alone])).toBe(false)
    expect(appliesOnRelease('bumpStrength', [alone, both])).toBe(true)
  })

  it('a colour in a bake goes on release, whichever surface bakes', () => {
    expect(appliesOnRelease('color', [surface(), surface({ colorBaked: true })])).toBe(true)
    expect(appliesOnRelease('color', [surface()])).toBe(false)
    expect(appliesOnRelease('roughness', [surface({ colorBaked: true })])).toBe(false)
  })
})

describe('going back', () => {
  it('one value goes back alone, sheen with its roughness', () => {
    expect(resetOf('roughness')).toEqual({ roughness: null })
    expect(resetOf('sheenColor')).toEqual({ sheenColor: null, sheenRoughness: null })
  })

  it("the section's reset takes the table's values and none of the rest", () => {
    const all = valuesReset()
    expect(Object.values(all).every((v) => v === null)).toBe(true)
    // and the named metal, which the looks set under the Surface section
    expect(Object.keys(all).sort()).toEqual([...SURFACE_VALUES.map((d) => d.key as string), 'metal'].sort())
    for (const stays of ['recolor', 'tone', 'baseMap', 'uvScaleU', 'fabric', 'makeupColor', 'scatterScale']) expect(all).not.toHaveProperty(stays)
  })

  it('every value a look sets has a row, so it shows and comes off', () => {
    const keys = SURFACE_VALUES.map((d) => d.key as string)
    for (const k of LOOK_KEYS) expect(keys).toContain(k)
  })

  it('an edit anywhere counts', () => {
    expect(isEdited([surface(), surface({ edited: ['color'] })], 'color')).toBe(true)
    expect(isEdited([surface()], 'color')).toBe(false)
  })
})

describe('the group an edit can go to', () => {
  const items = {
    'm:1': surface({ name: 'Torso', kind: 'skin', meshes: [0] }),
    'm:2': surface({ name: 'Arms', kind: 'skin', meshes: [1] }),
    'm:3': surface({ name: 'Button', kind: 'other', meshes: [2] }),
    'm:4': surface({ name: 'Cloth', kind: 'other', meshes: [2, 3] }),
    'm:5': surface({ name: 'Lamp', kind: 'other', meshes: [4] }),
  }

  it('is one kind of the figure, by name', () => {
    expect(surfaceGroup(items, 'm:1')).toEqual(['m:2', 'm:1'])
  })

  it('is those on the same meshes for a prop', () => {
    expect(surfaceGroup(items, 'm:3')).toEqual(['m:3', 'm:4'])
    expect(surfaceGroup(items, 'm:5')).toEqual(['m:5'])
  })

  it("is the garment's whatever their kind, as the Wardrobe tab has them", () => {
    expect(surfaceGroup(items, 'm:3', ['m:3', 'm:1'])).toEqual(['m:3', 'm:1'])
  })

  it('is nothing with nothing picked', () => {
    expect(surfaceGroup(items, null)).toEqual([])
    expect(surfaceGroup(items, 'm:9')).toEqual([])
  })
})

it('names a model\'s shader', () => {
  expect(SHADER_LABELS.gltf).toBe('glTF')
})
