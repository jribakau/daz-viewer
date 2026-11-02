import { describe, expect, it } from 'vitest'
import { clothStrength, clothSwitch, colorChoices, hairSets, irayCandidates, isHair, itemSurfaces, keepShape, surfaceGroups, tintTargets, wornEntryState, wornShelves } from '../src/lib/wornSurfaces'
import { oneStep, type Command } from '../src/lib/native/oneStep'
import type { MaterialItem, WornItemInfo } from '../src/lib/native/materials'
import type { Item, Product, RelHit, Variant } from '../src/lib/libraryProducts'
import type { Fit } from '../src/lib/libraryFigures'

const surface = (name: string, kind: string, meshes: number[]): MaterialItem =>
  ({ name, kind, shader: 'iray', meshes, textures: [], values: {} as MaterialItem['values'], edited: [] }) as MaterialItem

const items: Record<string, MaterialItem> = {
  'm:0': surface('Body', 'skin', [0]),
  'm:1': surface('Head', 'skin', [0]),
  'm:2': surface('Hair', 'hair', [3]),
  'm:3': surface('Cap', 'other', [3]),
  'm:4': surface('Shirt', 'other', [5]),
}
const worn = {
  'i:2': { label: 'Shirt', kind: 'Clothing', meshes: [5] },
  'i:1': { label: 'Bob Hair', kind: 'Hair', meshes: [3] },
  'i:3': { label: 'Ring', kind: 'Prop', meshes: [9] },
}

describe('the Wardrobe list', () => {
  const LENA = 'People/Genesis 9/Hair/Daz Originals/Lena Festival Long Curls Hair/Lena Festival Curls and Braid.duf'
  const DRESS = 'People/Genesis 9/Clothing/Sue Yee/SU High Collar Dress/SU High Collar Dress (full Outfit) G9.duf'
  // as the screenshot's figure wears them, in the topic's order: its keys sort as text
  const figure: Record<string, WornItemInfo> = {
    'i:1': { label: 'Genesis 9 Eyelashes', kind: 'Hair', rel: 'data/DAZ 3D/Genesis 9/Genesis 9 Eyelashes/Tools/Script Loads/Genesis 9 Eyelashes.duf' },
    'i:10': { label: 'Lena Festival Long Curls G9', kind: 'Hair', rel: LENA, visible: true },
    'i:11': { label: 'SU High Collar Dress Belt G9', kind: 'Clothing', rel: DRESS },
    'i:12': { label: 'SU High Collar Dress G9', kind: 'Clothing', rel: DRESS },
    'i:2': { label: 'Genesis 9 Tear', kind: 'Anatomy', rel: 'data/DAZ 3D/Genesis 9/Genesis 9 Tear/Tools/Script Loads/Genesis 9 Tear.duf' },
    'i:7': { label: 'G9 Eyebrows Card Style 06', kind: 'Hair', rel: 'data/DAZ 3D/Genesis 9 Starter Essentials/Eyebrows.duf' },
    'i:8': { label: 'Lena Festival Hair Base G9', kind: 'Hair', rel: LENA.toUpperCase() },
    'i:9': { label: 'Lena Festival Haircap G9', kind: 'Hair', rel: LENA },
  }
  const shelf = (worn: Record<string, WornItemInfo>, key: string) => wornShelves(worn).find((s) => s.key === key)

  it('puts the pieces of one file in one row, under the file\'s name, however their ids sort', () => {
    const [row, ...rest] = shelf(figure, 'hair')!.entries
    expect(rest).toEqual([])
    expect(row.label).toBe('Lena Festival Curls and Braid')
    expect(row.key).toBe('i:8')
    expect(row.pieces.map((p) => p.id)).toEqual(['i:8', 'i:9', 'i:10'])
  })

  it('orders the headings, and leaves out one with nothing under it', () => {
    expect(wornShelves(figure).map((s) => s.title)).toEqual(['Hair', 'Clothing', 'Body'])
    expect(wornShelves({ 'i:1': { label: 'Ring', kind: 'Prop' } }).map((s) => s.title)).toEqual(['Props'])
    expect(wornShelves(undefined)).toEqual([])
    expect(wornShelves({})).toEqual([])
  })

  it('lists brows and lashes with the body, and a brown hair with the hair', () => {
    expect(shelf(figure, 'body')!.entries.map((e) => e.label)).toEqual(['Genesis 9 Eyelashes', 'Genesis 9 Tear', 'G9 Eyebrows Card Style 06'])
    expect(wornShelves({ 'i:1': { label: 'Brown Long Hair', kind: 'Hair' } })[0].key).toBe('hair')
    expect(wornShelves({ 'i:1': { label: 'Splash Hair', kind: 'Hair' } })[0].key).toBe('hair')
  })

  it("keeps a piece's own name, and items of the figure's own file apart", () => {
    expect(shelf(figure, 'clothing')!.entries[0].label).toBe('SU High Collar Dress (full Outfit) G9')
    expect(wornShelves({ 'i:1': { label: 'Curls', kind: 'Hair', rel: LENA } })[0].entries[0].label).toBe('Curls')
    expect(wornShelves({ 'i:1': { label: 'A', kind: 'Hair' }, 'i:2': { label: 'B', kind: 'Hair' } })[0].entries.map((e) => e.key)).toEqual(['i:1', 'i:2'])
  })

  it("adds up a set's switches, a part that can't simulate left out", () => {
    const cloth = (on: boolean, strands = true) => ({ able: true, native: false, on, strength: 1, strands })
    const state = wornEntryState({
      pieces: [
        { id: 'i:8', item: { label: 'Base', visible: true, cloth: { ...cloth(false), able: false } } },
        { id: 'i:9', item: { label: 'Cap', visible: false, keepFull: true, cloth: cloth(true) } },
        { id: 'i:10', item: { label: 'Curls', visible: true, reduced: 'half its strands', cloth: cloth(true) } },
      ],
    })
    expect(state.shown.map((p) => p.id)).toEqual(['i:8', 'i:10'])
    expect(state.kept.map((p) => p.id)).toEqual(['i:9'])
    expect(state.able.map((p) => p.id)).toEqual(['i:9', 'i:10'])
    expect(state.draped.map((p) => p.id)).toEqual(['i:9', 'i:10'])
    // a hidden part shows no Volume, as its own row doesn't
    expect(state.strands.map((p) => p.id)).toEqual(['i:10'])
    expect(state.reduced).toBe('half its strands')
  })
})

describe('oneStep', () => {
  const recorder = () => {
    const sent: string[] = []
    return { sent, send: async (cmd: string, args: Record<string, unknown>) => void sent.push(`${cmd} ${(args.item as string) ?? (args.label as string) ?? ''}`.trim()) }
  }
  const hide = (...items: string[]): Command[] => items.map((item) => ['wardrobe.visible', { item }])

  it('wraps several commands in a group of the history, in order', async () => {
    const { sent, send } = recorder()
    await oneStep(send, 'Hide Lena', hide('i:8', 'i:9'), () => {})
    expect(sent).toEqual(['history.begin Hide Lena', 'wardrobe.visible i:8', 'wardrobe.visible i:9', 'history.end'])
  })

  it('sends one command alone, and none for none', async () => {
    const { sent, send } = recorder()
    await oneStep(send, 'Hide', hide('i:8'), () => {})
    await oneStep(send, 'Hide', [], () => {})
    expect(sent).toEqual(['wardrobe.visible i:8'])
  })

  it('keeps a second click out of the first group', async () => {
    const { sent, send } = recorder()
    await Promise.all([oneStep(send, 'A', hide('i:1', 'i:2'), () => {}), oneStep(send, 'B', hide('i:3', 'i:4'), () => {})])
    expect(sent).toEqual(['history.begin A', 'wardrobe.visible i:1', 'wardrobe.visible i:2', 'history.end', 'history.begin B', 'wardrobe.visible i:3', 'wardrobe.visible i:4', 'history.end'])
  })

  it('ends the group when a command fails, sends the rest and reports it', async () => {
    const { sent, send } = recorder()
    const failed: unknown[] = []
    const flaky = (cmd: string, args: Record<string, unknown>) => (args.item === 'i:1' ? Promise.reject(new Error('gone')) : send(cmd, args))
    await oneStep(flaky, 'A', hide('i:1', 'i:2'), (e) => failed.push(e))
    expect(sent).toEqual(['history.begin A', 'wardrobe.visible i:2', 'history.end'])
    expect(failed).toHaveLength(1)
  })

  it('sends nothing when the group cannot begin, and says so once', async () => {
    const { sent, send } = recorder()
    const failed: unknown[] = []
    const opening = (cmd: string, args: Record<string, unknown>) => (cmd === 'history.begin' ? Promise.reject(new Error('Not while a scene opens')) : send(cmd, args))
    await oneStep(opening, 'A', hide('i:1', 'i:2'), (e) => failed.push(e))
    expect(sent).toEqual([])
    expect(failed).toHaveLength(1)
  })
})

describe('Keep shape', () => {
  it('has the file a quarter along when its weights leave room to loosen', () => {
    expect(keepShape({ strength: 1, loosest: 2 })).toBe(0.25)
    expect(clothStrength(0.25, 2)).toBe(1)
    expect(clothStrength(0, 2)).toBe(2)
    expect(clothStrength(1, 2)).toBeCloseTo(0.3)
  })

  it('has the file at the left end when there is nothing looser', () => {
    expect(keepShape({ strength: 1, loosest: 1 })).toBe(0)
    expect(keepShape({ strength: 1 })).toBe(0)
    expect(clothStrength(0)).toBe(1)
    expect(clothStrength(1)).toBeCloseTo(0.3)
  })

  it('reads back the position it was set from', () => {
    for (const loosest of [1, 2])
      for (let step = 0; step <= 20; step++) expect(keepShape({ strength: clothStrength(step / 20, loosest), loosest })).toBeCloseTo(step / 20)
  })

  it('keeps a saved strength past either end on the slider', () => {
    expect(keepShape({ strength: 2, loosest: 1 })).toBe(0)
    expect(keepShape({ strength: 0, loosest: 2 })).toBe(1)
  })
})

describe('worn surfaces', () => {
  it("makes one hair of the pieces worn from one file (Lena's cap, base and curls), and leaves brows and the rest apart", () => {
    const lena = 'People/Genesis 9/Hair/Lena Festival Curls and Braid.duf'
    const pieces = {
      'i:5': { label: 'Lena Festival Base G9', kind: 'Hair', rel: lena, meshes: [5] },
      'i:6': { label: 'Lena Festival Haircap G9', kind: 'Hair', rel: lena.replace(/\//g, '\\'), meshes: [6] },
      'i:7': { label: 'Lena Festival Long Curls G9', kind: 'Hair', rel: lena, meshes: [7] },
      'i:8': { label: 'Card Eyebrows', kind: 'Hair', rel: 'Eyebrows/Card Eyebrows.duf', meshes: [8] },
      'i:9': { label: 'Shirt', kind: 'Clothing', rel: lena, meshes: [9] },
    }
    const groups = [
      { key: 'i:8', label: 'Card Eyebrows', kind: 'Hair', ids: ['m:8'] },
      { key: 'i:5', label: 'Lena Festival Base G9', kind: 'Hair', ids: ['m:5'] },
      { key: 'i:6', label: 'Lena Festival Haircap G9', kind: 'Hair', ids: ['m:6'] },
      { key: 'i:7', label: 'Lena Festival Long Curls G9', kind: 'Hair', ids: ['m:7', 'm:70'] },
      { key: 'i:9', label: 'Shirt', kind: 'Clothing', ids: ['m:9'] },
    ]
    expect(hairSets(groups, pieces)).toEqual([
      { key: 'i:8', items: ['i:8'], label: 'Card Eyebrows', ids: ['m:8'] },
      { key: 'i:5', items: ['i:5', 'i:6', 'i:7'], label: 'Lena Festival Curls and Braid', ids: ['m:5', 'm:6', 'm:7', 'm:70'] },
    ])
  })

  it("finds an item's surfaces by its meshes", () => {
    expect(itemSurfaces(items, worn['i:1'])).toEqual(['m:2', 'm:3'])
    expect(itemSurfaces(items, {})).toEqual([])
  })

  it('groups the figure first, then each worn item by label, by name within, and leaves out an item without surfaces', () => {
    expect(surfaceGroups(items, worn, 'Leyla')).toEqual([
      { key: 'own', label: 'Leyla', kind: null, ids: ['m:0', 'm:1'] },
      { key: 'i:1', label: 'Bob Hair', kind: 'Hair', ids: ['m:3', 'm:2'] },
      { key: 'i:2', label: 'Shirt', kind: 'Clothing', ids: ['m:4'] },
    ])
    // a model: one group of its own
    expect(surfaceGroups({ 'm:0': items['m:0'] }, {}, 'Chair')).toEqual([{ key: 'own', label: 'Chair', kind: null, ids: ['m:0'] }])
  })

  it("tints a hair's hair surfaces, or all of them when none reads as hair", () => {
    expect(isHair(worn['i:1'])).toBe(true)
    expect(isHair(worn['i:2'])).toBe(false)
    expect(tintTargets(items, ['m:2', 'm:3'])).toEqual(['m:2'])
    expect(tintTargets(items, ['m:3', 'm:4'])).toEqual(['m:3', 'm:4'])
  })

  it("offers a worn piece's colours, then its set's, each as the file that suits the piece as worn", () => {
    const file = (f: string, fits: Fit[] = []) => ({ file: f, fits, renderer: 'iray' as const })
    const variant = (key: string, files: ReturnType<typeof file>[]): Variant => ({ key, name: key, label: key, group: '', thumb: `${key}.png`, files, link: 'name' })
    const g9: Fit = { gen: 'g9', gender: 'female' }
    const g8: Fit = { gen: 'g8', gender: 'female' }
    const item = { key: 'bob', name: 'Bob Hair', files: [file('Hair/Bob G9.duf', [g9])], variants: [variant('Blonde', [file('Hair/Blonde G8.duf', [g8]), file('Hair/Blonde G9.duf', [g9])]), variant('Black', [file('Hair/Black.duf')])] } as unknown as Item
    const product = { key: 'p', name: 'Bob', items: [item], colors: [variant('Set red', [file('Hair/Red.duf')]), variant('Black again', [file('Hair/Black.duf')])] } as unknown as Product
    const hit: RelHit = { rel: 'Hair/Bob G9.duf', product, item }
    const tiles = colorChoices(hit, 'hair/bob g9.duf')
    expect(tiles.map((t) => [t.name, t.rel])).toEqual([
      ['Blonde', 'Hair/Blonde G9.duf'],
      ['Black', 'Hair/Black.duf'],
      ['Set red', 'Hair/Red.duf'],
    ])
    expect(colorChoices(undefined, 'x.duf')).toEqual([])
  })

  it('offers the renderer every colour file of a piece and its set, for it to pick an installed Iray one', () => {
    const file = (f: string, renderer: 'iray' | '3delight' | '' = '') => ({ file: f, fits: [], renderer })
    const variant = (key: string, files: ReturnType<typeof file>[]): Variant => ({ key, name: key, label: key, group: '', thumb: '', files, link: 'name' })
    // the Basic Wear Boxers' colours: an Iray and a 3Delight file each; most Iray presets' paths name no renderer
    const item = {
      variants: [
        variant('Black', [file('Materials/Iray/Boxers Black Iray.duf', 'iray'), file('Materials/3Delight/Boxers Black.duf', '3delight')]),
        variant('Grey', [file('Materials/Iray/Boxers Grey Iray.duf', 'iray'), file('Materials/Boxers Grey.duf')]),
      ],
    }
    const product = { colors: [variant('Black again', [file('materials/iray/boxers black iray.duf', 'iray')]), variant('Set', [file('Materials/Set.duf')])] }
    expect(irayCandidates(item, product)).toEqual([
      'Materials/Iray/Boxers Black Iray.duf',
      'Materials/3Delight/Boxers Black.duf',
      'Materials/Iray/Boxers Grey Iray.duf',
      'Materials/Boxers Grey.duf',
      'Materials/Set.duf',
    ])
    expect(irayCandidates(item, product, 2)).toHaveLength(2)
    expect(irayCandidates(undefined, undefined)).toEqual([])
  })
})

describe('the dForce switch', () => {
  it('is Gravity on hair and Cloth on anything else', () => {
    expect(clothSwitch({ kind: 'Hair', cloth: { native: true, strands: true } }).label).toBe('Gravity')
    expect(clothSwitch({ kind: 'Hair', cloth: { native: false } }).label).toBe('Gravity')
    // a strand hair the library files under something else is still hair
    expect(clothSwitch({ kind: 'Clothing', cloth: { native: true, strands: true } }).label).toBe('Gravity')
    expect(clothSwitch({ kind: 'Clothing', cloth: { native: true } }).label).toBe('Cloth')
    expect(clothSwitch({ kind: 'Clothing', cloth: { native: false } }).title).toContain('default dForce settings')
  })
})
