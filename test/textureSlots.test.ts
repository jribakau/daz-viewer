// A garment surface's map rows, the values that swap a map, the UV transform and the size text.

import { describe, expect, it } from 'vitest'
import {
  fileName,
  isDefaultUv,
  isSquare,
  MAP_KEYS,
  removeValues,
  replaceValues,
  restoreValues,
  sizeText,
  SLOTS,
  slotRows,
  TEXTURE_EXTENSIONS,
  tileValues,
  uvOf,
  uvResetValues,
  UV_DEFAULTS,
} from '../src/lib/textureSlots'
import type { MaterialItem } from '../src/lib/native/materials'

const slot = (key: string) => SLOTS.find((s) => s.key === key)!

describe('texture slots', () => {
  it('has the five swappable slots, labelled as the renderer labels them, each with its value key', () => {
    expect(SLOTS.map((s) => [s.key, s.label, s.value])).toEqual([
      ['base', 'Base colour', 'baseMap'],
      ['opacity', 'Cutout', 'opacityMap'],
      ['normal', 'Normal', 'normalMap'],
      ['bump', 'Bump', 'bumpMap'],
      ['roughness', 'Roughness', 'roughnessMap'],
    ])
    expect(MAP_KEYS).toEqual(['baseMap', 'opacityMap', 'normalMap', 'bumpMap', 'roughnessMap'])
    expect(TEXTURE_EXTENSIONS).toEqual(expect.arrayContaining(['png', 'jpg', 'jpeg', 'tif', 'tiff', 'bmp', 'tga', 'webp']))
  })

  it("merges the surface's maps with the empty slots, and keeps the maps it can't swap after them", () => {
    const item: Pick<MaterialItem, 'textures' | 'edited'> = {
      edited: ['normalMap', 'opacityMap'],
      textures: [
        { slot: 'base', label: 'Base colour', file: 'shirt.jpg', rel: '/Runtime/Textures/Shirt/shirt.jpg', edited: false },
        { slot: 'normal', label: 'Normal', file: 'denim.png', rel: '/Runtime/Textures/FigureViewer/User/ab/denim.png', edited: true },
        { slot: 'opacity', label: 'Cutout', file: 'lace.png', rel: '', edited: true },
        { slot: 'detail', label: 'Detail', file: 'denim-height.png', rel: '/Runtime/Textures/FigureViewer/Fabrics/v1/denim-height.png', edited: false },
      ],
    }
    const rows = slotRows(item)
    expect(rows.map((r) => [r.slot?.key ?? null, r.state, r.edited])).toEqual([
      ['base', 'map', false],
      ['opacity', 'removed', true],
      ['normal', 'map', true],
      ['bump', 'empty', false],
      ['roughness', 'empty', false],
      [null, 'map', false],
    ])
    expect(rows[0]).toMatchObject({ label: 'Base colour', file: 'shirt.jpg', rel: '/Runtime/Textures/Shirt/shirt.jpg' })
    expect(rows[5].label).toBe('Detail')
  })

  it('reads a map entry from before slots and paths as a map, and an edit with no entry as edited', () => {
    const rows = slotRows({ edited: ['bumpMap'], textures: [{ label: 'Translucency', file: 't.jpg' }] })
    expect(rows[3]).toMatchObject({ state: 'empty', edited: true })
    expect(rows[5]).toMatchObject({ slot: null, state: 'map', rel: '', file: 't.jpg' })
  })

  it('replaces, removes and restores a map through its value key', () => {
    expect(replaceValues(slot('base'), '/Runtime/Textures/a.png')).toEqual({ baseMap: '/Runtime/Textures/a.png' })
    expect(removeValues(slot('roughness'))).toEqual({ roughnessMap: '' })
    expect(restoreValues(slot('normal'))).toEqual({ normalMap: null })
  })
})

describe('UV transform', () => {
  it('reads the defaults where the topic has nothing, and knows them', () => {
    expect(uvOf({})).toEqual(UV_DEFAULTS)
    expect(isDefaultUv(uvOf({}))).toBe(true)
    const uv = uvOf({ uvScaleU: 2, uvRotation: 45 })
    expect(uv).toEqual({ uvScaleU: 2, uvScaleV: 1, uvOffsetU: 0, uvOffsetV: 0, uvRotation: 45 })
    expect(isDefaultUv(uv)).toBe(false)
    expect(uvResetValues()).toEqual({ uvScaleU: null, uvScaleV: null, uvOffsetU: null, uvOffsetV: null, uvRotation: null })
  })

  it('moves both tilings together while kept square, else the one changed', () => {
    expect(tileValues('u', 3, true)).toEqual({ uvScaleU: 3, uvScaleV: 3 })
    expect(tileValues('v', 2, true)).toEqual({ uvScaleU: 2, uvScaleV: 2 })
    expect(tileValues('v', 2, false)).toEqual({ uvScaleV: 2 })
    expect(isSquare(uvOf({ uvScaleU: 2, uvScaleV: 2 }))).toBe(true)
    expect(isSquare(uvOf({ uvScaleU: 2 }))).toBe(false)
  })
})

describe('map sizes', () => {
  it('says the pixel size and the bytes', () => {
    expect(sizeText({ width: 2048, height: 2048, bytes: 5_300_000 })).toBe('2048×2048 · 5.3 MB')
    expect(sizeText({ width: 512, height: 256, bytes: 340_400 })).toBe('512×256 · 340 KB')
    expect(sizeText({ width: 1, height: 1, bytes: 68 })).toBe('1×1 · 68 B')
  })
})

describe('fileName', () => {
  it("shows a map's file name as written, not as the renderer encodes it", () => {
    expect(fileName('My%20Shop%20Denim.png')).toBe('My Shop Denim.png')
    expect(slotRows({ textures: [{ slot: 'base', label: 'Base colour', file: 'a%20b.jpg', rel: '/Runtime/a%20b.jpg' }], edited: [] })[0].file).toBe('a b.jpg')
  })

  it('keeps a name that is not valid percent-encoding', () => {
    expect(fileName('100%.png')).toBe('100%.png')
  })
})
