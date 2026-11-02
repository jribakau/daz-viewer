// What the Wardrobe tab lists and the Material tab keeps: the body's surfaces, the row a picked
// surface is on, a row's surfaces, whether it was changed, and the count on the tab.

import { describe, expect, it } from 'vitest'
import { bodyGroups, entryEdited, entryOf, entrySurfaces, isBodyItem, wardrobeCount, wornGroupOf } from '../src/lib/wardrobe'
import { surfaceGroups, wornShelves } from '../src/lib/wornSurfaces'
import type { MaterialItem, WornItemInfo } from '../src/lib/native/materials'

const surface = (name: string, kind: string, meshes: number[], edited: string[] = []): MaterialItem =>
  ({ name, kind, shader: 'iray', meshes, textures: [], values: {} as MaterialItem['values'], edited }) as MaterialItem

const LENA = 'People/Genesis 9/Hair/Lena/Lena Curls.duf'
const items: Record<string, MaterialItem> = {
  'm:0': surface('Body', 'skin', [0]),
  'm:1': surface('Curls', 'hair', [3]),
  'm:2': surface('Cap', 'other', [4]),
  'm:3': surface('Shirt Front', 'other', [5]),
  'm:4': surface('Buttons', 'other', [5], ['color']),
  'm:5': surface('Ring', 'other', [9]),
  'm:6': surface('Brows', 'hair', [6]),
  'm:7': surface('Tear', 'other', [7]),
}
const worn: Record<string, WornItemInfo> = {
  'i:1': { label: 'Lena Curls', kind: 'Hair', rel: LENA, meshes: [3] },
  'i:2': { label: 'Shirt', kind: 'Clothing', meshes: [5], visible: true },
  'i:3': { label: 'Ring', kind: 'Prop', meshes: [9], color: 'Ring/Gold.duf' },
  'i:4': { label: 'Lena Cap', kind: 'Hair', rel: LENA, meshes: [4] },
  'i:5': { label: 'G9 Eyebrows', kind: 'Hair', meshes: [6] },
  'i:6': { label: 'Genesis 9 Tear', kind: 'Anatomy', meshes: [7] },
}
const groups = surfaceGroups(items, worn, 'Figure')
const shelves = wornShelves(worn)

describe('the body and the wardrobe', () => {
  it('keeps anatomy, brows and lashes with the body, and hair, clothing and props apart', () => {
    expect(isBodyItem(worn['i:5'])).toBe(true)
    expect(isBodyItem(worn['i:6'])).toBe(true)
    expect(isBodyItem({ label: 'Genesis 9 Eyelashes', kind: 'Hair' })).toBe(true)
    expect(['i:1', 'i:2', 'i:3'].map((k) => isBodyItem(worn[k]))).toEqual([false, false, false])
    expect(isBodyItem(undefined)).toBe(false)
  })

  it("gives the Material tab the figure's own surfaces and its body items'", () => {
    expect(bodyGroups(groups, worn).map((g) => g.key)).toEqual(['own', 'i:5', 'i:6'])
  })

  it('finds the worn item a surface is on, and none for the body', () => {
    expect(wornGroupOf(groups, worn, 'm:4')?.key).toBe('i:2')
    expect(wornGroupOf(groups, worn, 'm:1')?.key).toBe('i:1')
    expect(wornGroupOf(groups, worn, 'm:5')?.key).toBe('i:3')
    for (const body of ['m:0', 'm:6', 'm:7', null]) expect(wornGroupOf(groups, worn, body)).toBeNull()
  })

  it('finds the row of a piece, a hair worn as several pieces being one row', () => {
    expect(entryOf(shelves, 'i:4')?.key).toBe('i:1')
    expect(entryOf(shelves, 'i:1')?.pieces.map((p) => p.id)).toEqual(['i:1', 'i:4'])
    expect(entryOf(shelves, 'i:2')?.label).toBe('Shirt')
    expect(entryOf(shelves, 'i:9')).toBeNull()
    expect(entryOf(shelves, null)).toBeNull()
  })

  it("gives a row's surfaces, piece by piece", () => {
    expect(entrySurfaces(groups, entryOf(shelves, 'i:1'))).toEqual(['m:1', 'm:2'])
    expect(entrySurfaces(groups, entryOf(shelves, 'i:2'))).toEqual(['m:4', 'm:3'])
    expect(entrySurfaces(groups, null)).toEqual([])
  })

  it('marks a row changed by a surface edit or a colour preset on a piece', () => {
    const shirt = entryOf(shelves, 'i:2')!
    expect(entryEdited(items, ['m:3', 'm:4'], shirt)).toBe(true)
    expect(entryEdited(items, ['m:3'], shirt)).toBe(false)
    expect(entryEdited(items, [], entryOf(shelves, 'i:3')!)).toBe(true)
  })

  it("counts the rows put on, not the body's", () => {
    expect(wardrobeCount(shelves)).toBe(3)
    expect(wardrobeCount([])).toBe(0)
  })
})
