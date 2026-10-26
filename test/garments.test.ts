// The garments the Clothes tab lists, the garment a picked surface is on, and its surfaces.

import { describe, expect, it } from 'vitest'
import { garmentEdited, garmentOfSurface, garments, garmentSurfaces, isGarment } from '../src/lib/garments'
import { surfaceGroups } from '../src/lib/wornSurfaces'
import type { MaterialItem, WornItemInfo } from '../src/lib/native/materials'

const surface = (name: string, kind: string, meshes: number[], edited: string[] = []): MaterialItem =>
  ({ name, kind, shader: 'iray', meshes, textures: [], values: {} as MaterialItem['values'], edited }) as MaterialItem

const items: Record<string, MaterialItem> = {
  'm:0': surface('Body', 'skin', [0]),
  'm:1': surface('Hair', 'hair', [3]),
  'm:2': surface('Shirt Front', 'other', [5]),
  'm:3': surface('Buttons', 'other', [5], ['color']),
  'm:4': surface('Ring', 'other', [9]),
  'm:5': surface('Genitals', 'skin', [7]),
}
const worn: Record<string, WornItemInfo> = {
  'i:2': { label: 'Shirt', kind: 'Clothing', meshes: [5], visible: true },
  'i:1': { label: 'Bob Hair', kind: 'Hair', meshes: [3] },
  'i:3': { label: 'Ring', kind: 'Prop', meshes: [9], visible: false, color: 'Ring/Gold.duf' },
  'i:4': { label: 'Anatomy', kind: 'Anatomy', meshes: [7] },
}
const groups = surfaceGroups(items, worn, 'Figure')

describe('garments', () => {
  it('lists clothing and worn props by name, not hair or anatomy', () => {
    expect(garments(worn).map((g) => g.key)).toEqual(['i:3', 'i:2'])
    expect(garments(worn)[0]).toEqual({ key: 'i:3', label: 'Ring', kind: 'Prop', rel: '', visible: false })
    expect(garments(undefined)).toEqual([])
    expect(isGarment({ kind: 'hair' })).toBe(false)
    expect(isGarment({ kind: 'anatomy' })).toBe(false)
    expect(isGarment(undefined)).toBe(false)
  })

  it('names a garment without a label by its file, and calls one without a kind clothing', () => {
    expect(garments({ 'i:9': { rel: 'Shoes/Boots.duf' } })[0]).toMatchObject({ label: 'Shoes/Boots.duf', kind: 'Clothing', visible: true })
  })

  it("finds the garment a surface is on, and none for the figure's own, a hair's or anatomy's", () => {
    expect(garmentOfSurface(groups, worn, 'm:3')?.key).toBe('i:2')
    expect(garmentOfSurface(groups, worn, 'm:4')?.key).toBe('i:3')
    expect(garmentOfSurface(groups, worn, 'm:0')).toBeNull()
    expect(garmentOfSurface(groups, worn, 'm:1')).toBeNull()
    expect(garmentOfSurface(groups, worn, 'm:5')).toBeNull()
    expect(garmentOfSurface(groups, worn, null)).toBeNull()
  })

  it("gives a garment's surfaces by name, and none for one not worn", () => {
    expect(garmentSurfaces(groups, 'i:2')).toEqual(['m:3', 'm:2'])
    expect(garmentSurfaces(groups, 'i:8')).toEqual([])
    expect(garmentSurfaces(groups, null)).toEqual([])
  })

  it('marks a garment changed by a surface edit or a colour preset', () => {
    expect(garmentEdited(items, ['m:2', 'm:3'], worn['i:2'])).toBe(true)
    expect(garmentEdited(items, ['m:2'], worn['i:2'])).toBe(false)
    expect(garmentEdited(items, ['m:4'], worn['i:3'])).toBe(true)
    expect(garmentEdited(items, ['m:4'], { color: null })).toBe(false)
  })
})
