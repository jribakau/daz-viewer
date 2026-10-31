// The morph panel's list: dials sorted into a character editor's tabs from what their files say of
// them, using real Genesis 9 values.

import { describe, expect, it } from 'vitest'
import { changedShapeSliders, dialLabel, morphRows, morphTabs, placeOf, pushRecentMorphs, toggleFavorite, type MorphChannel } from '../src/lib/morphList'
import { gridWindow } from '../src/components/virtualGrid'

function dial(label: string, path: string, region = '', kind = 'Modifier/Shape', over: Partial<MorphChannel> = {}): MorphChannel {
  return { name: label.replace(/\s/g, '_'), label, group: 'Folder', value: 0, min: 0, max: 1, path, region, kind, ...over }
}

const none = () => 0

describe('general body sliders', () => {
  const slider = (label: string, region: string, over: Partial<MorphChannel> = {}) => dial(label, '', region, 'Modifier/FvShape', { min: -1, max: 1, ...over })

  it('have a tab of their own, first, sorted by the part of the body', () => {
    expect(placeOf(slider('Height', 'Actor'))).toEqual({ tab: 'shape', section: 'Overall' })
    expect(placeOf(slider('Waist', 'Waist'))).toEqual({ tab: 'shape', section: 'Torso' })
    expect(placeOf(slider('Thighs', 'Legs'))).toEqual({ tab: 'shape', section: 'Legs' })
    const tabs = morphTabs([dial('Proportion Height', '/Full Body/Base', 'Actor'), slider('Thighs', 'Legs'), slider('Height', 'Actor')], none)
    expect(tabs.map((t) => t.tab)).toEqual(['shape', 'body'])
    expect(tabs[0].sections.map((s) => s.section)).toEqual(['Overall', 'Legs'])
  })

  it('say which of them have moved, and nothing else does', () => {
    const channels = [slider('Waist', 'Waist', { value: -0.5 }), slider('Thighs', 'Legs'), dial('Proportion Height', '/Full Body/Base', 'Actor', 'Modifier/Shape', { value: 1 })]
    expect(changedShapeSliders(channels)).toEqual(['Waist'])
  })
})

describe('placeOf', () => {
  it('finds a whole character, its head and its body, whichever folder they are in', () => {
    expect(placeOf(dial('Madison 9', '/People/Feminine', 'Actor', 'Modifier/Pose'))).toEqual({ tab: 'character', section: 'Whole character' })
    expect(placeOf(dial('Madison 9 Head', '/People/Feminine', 'Head'))).toEqual({ tab: 'character', section: 'Head only' })
    expect(placeOf(dial('Madison 9 Body', '/Full Body/People/Feminine', 'Actor'))).toEqual({ tab: 'character', section: 'Body only' })
    // a maker's own folder
    expect(placeOf(dial('Danity Head', '/AmourEtLuxure', 'Head'))).toEqual({ tab: 'character', section: 'Head only' })
    expect(placeOf(dial('Scarla_Body', '/Morphs/Morph Loader'))).toEqual({ tab: 'character', section: 'Body only' })
    expect(placeOf(dial('Madison 9 Body HD Details', '/Full Body/People/Feminine', 'Actor'))).toEqual({ tab: 'character', section: 'Details' })
    expect(placeOf(dial('HID Ida 9 Breasts', '/People/Feminine/Real World', 'Chest'))).toEqual({ tab: 'character', section: 'Details' })
  })

  it('puts proportions on the Body tab by the region their file names', () => {
    expect(placeOf(dial('Proportion Height', '/Full Body/Base', 'Actor'))).toEqual({ tab: 'body', section: 'Overall' })
    expect(placeOf(dial('Proportion Larger', '/Full Body/Base', 'Actor'))).toEqual({ tab: 'body', section: 'Overall' })
    expect(placeOf(dial('Proportion Legs Length', '/Base', 'Legs'))).toEqual({ tab: 'body', section: 'Legs' })
    expect(placeOf(dial('Proportion Arms Length', '/Base', 'Arms'))).toEqual({ tab: 'body', section: 'Arms' })
    expect(placeOf(dial('Proportion Shoulder Width', '/Base', 'Arms'))).toEqual({ tab: 'body', section: 'Arms' })
    expect(placeOf(dial('Proportion Chest Depth', '/Base', 'Chest'))).toEqual({ tab: 'body', section: 'Chest' })
    expect(placeOf(dial('Proportion Torso Length', '/Base', 'Waist'))).toEqual({ tab: 'body', section: 'Torso' })
    expect(placeOf(dial('Proportion Hand Size', '/Base', 'Hands'))).toEqual({ tab: 'body', section: 'Hands' })
    expect(placeOf(dial('Proportion Toes Length', '/Base', 'Feet'))).toEqual({ tab: 'body', section: 'Feet' })
    expect(placeOf(dial('Proportion Head Size', '/Base', 'Head'))).toEqual({ tab: 'body', section: 'Head & neck' })
    expect(placeOf(dial('Proportion Neck Length', '/Neck/Base', 'Head'))).toEqual({ tab: 'body', section: 'Head & neck' })
    expect(placeOf(dial('Navel HD', '/Base', 'Waist'))).toEqual({ tab: 'body', section: 'Torso' })
    expect(placeOf(dial('Addy G9 Nails', '/Base', 'Hands'))).toEqual({ tab: 'body', section: 'Hands' })
    expect(placeOf(dial('Breasts Flatten', '/Pose Controls/Torso/Feminine', '', 'Modifier/Pose'))).toEqual({ tab: 'body', section: 'Chest' })
  })

  it('puts shape dials of the face under their feature', () => {
    expect(placeOf(dial('Asymmetry Brow Height Left', '/Brow/Base', 'Face'))).toEqual({ tab: 'face', section: 'Brow' })
    expect(placeOf(dial('Asymmetry Eyelids Crease Height Left', '/Base', 'Eyes'))).toEqual({ tab: 'face', section: 'Eyes' })
    expect(placeOf(dial('Asymmetry Nose Base Twist', '/Base', 'Nose'))).toEqual({ tab: 'face', section: 'Nose' })
    expect(placeOf(dial('Asymmetry Lip Lower Thickness Left', '/Lips/Base', 'Mouth'))).toEqual({ tab: 'face', section: 'Mouth & lips' })
    expect(placeOf(dial('Asymmetry Jaw Horizontal Balance', '/Cheeks and Jaw/Base', 'Face'))).toEqual({ tab: 'face', section: 'Cheeks & jaw' })
    expect(placeOf(dial('Asymmetry Ears 01 Left', '/Base', 'Ears'))).toEqual({ tab: 'face', section: 'Ears' })
    expect(placeOf(dial('Asymmetry Face Heart Left', '/Base', 'Face'))).toEqual({ tab: 'face', section: 'Overall' })
    expect(placeOf(dial('Eyelashes Curvature', '/Eyelashes/Base', 'Eyes'))).toEqual({ tab: 'face', section: 'Eyelashes' })
    expect(placeOf(dial('Toon Iris Oval', '/Base Anime', 'Eyes'))).toEqual({ tab: 'face', section: 'Eyes' })
    expect(placeOf(dial('Mouth Realism', '/Base', 'Mouth'))).toEqual({ tab: 'face', section: 'Mouth & lips' })
    // an asymmetry is not a character, though its label ends in "head"; a shape with no region says what it shapes
    expect(placeOf(dial('ATK asymmetry head', '/Base', 'Face'))).toEqual({ tab: 'face', section: 'Overall' })
    expect(placeOf(dial('Bimbo Lips', '/Bimbo Lips'))).toEqual({ tab: 'face', section: 'Mouth & lips' })
  })

  it('keeps what moves the face and the body away from their shape', () => {
    expect(placeOf(dial('Nose Sneer Left', '/Pose Controls/Head/Nose', '', 'Modifier/Pose'))).toEqual({ tab: 'expression', section: 'Nose' })
    expect(placeOf(dial('Nasal Compress', '/Pose Controls/Head/Nose/Adjustments', '', 'Modifier/Pose'))).toEqual({ tab: 'expression', section: 'Nose' })
    expect(placeOf(dial('AA', '/Pose Controls/Head/Visemes', '', 'Modifier/Pose'))).toEqual({ tab: 'expression', section: 'Visemes' })
    expect(placeOf(dial('Smile 01', '/Pose Controls/Head/Expressions/Z All Smiles Expressions/Full', '', 'Modifier/Pose'))).toEqual({ tab: 'expression', section: 'Z All Smiles' })
    expect(placeOf(dial('Misfit 01', '/Pose Controls/Head/Expressions 9/Misfit Expressions 9', '', 'Modifier/Pose'))).toEqual({ tab: 'expression', section: 'Misfit' })
    expect(placeOf(dial('Waist Bend', '/Pose Controls/Torso', '', 'Modifier/Pose'))).toEqual({ tab: 'pose', section: 'Torso' })
    expect(placeOf(dial('Fist Left', '/Pose Controls/Hands/Left', '', 'Modifier/Pose'))).toEqual({ tab: 'pose', section: 'Hands' })
  })

  it('finds what clothing does, and what is worn', () => {
    expect(placeOf(dial('Bikini Panties Pressure HD', '/Clothing/NewGuy/Cotton Panties Collection', 'Actor'))).toEqual({ tab: 'fit', section: 'Cotton Panties Collection' })
    expect(placeOf(dial('Super Socks Knee HD Pressure L', '/SY Super Socks', 'Legs'))).toEqual({ tab: 'fit', section: 'Skin under clothing' })
    expect(placeOf(dial('Dig into the Skin - Welt - L', '/Pose Controls/Legs/Torn Stockings', '', 'Modifier/Pose'))).toEqual({ tab: 'fit', section: 'Skin under clothing' })
    const worn: MorphChannel = { name: 'body_bs_LoosenBreasts@w6', label: 'Loosen Breasts', group: 'NC Bodysuit', value: 0, min: 0, max: 1 }
    expect(placeOf(worn)).toEqual({ tab: 'fit', section: 'NC Bodysuit' })
  })

  it('sends the rest to Other, and a dial not described yet stays with its folder', () => {
    expect(placeOf(dial('Developer Tools', '/Utilities', '', 'Modifier/Utility'))).toEqual({ tab: 'other', section: 'Utilities' })
    expect(placeOf(dial('Clone Genesis', '/Hidden/Clones', '', 'Modifier/Clone'))).toEqual({ tab: 'other', section: 'Clones' })
    expect(placeOf(dial('BroomBulge 01', '/IAmAFox'))).toEqual({ tab: 'other', section: 'IAmAFox' })
    const bare: MorphChannel = { name: 'x', label: 'x', group: 'Base', value: 0, min: 0, max: 1 }
    expect(placeOf(bare)).toEqual({ tab: 'other', section: 'Base' })
  })
})

describe('dialLabel', () => {
  it('leaves out what a row needs no reminding of', () => {
    expect(dialLabel(dial('Proportion Legs Length', '/Base', 'Legs'))).toBe('Legs Length')
    expect(dialLabel(dial('RKS_Leyla_Body', '/Full Body/People/Feminine', 'Actor'))).toBe('RKS Leyla Body')
    expect(dialLabel(dial('Eyelashes Curvature', '/Eyelashes/Base', 'Eyes'))).toBe('Eyelashes Curvature')
  })
})

const channels = [
  dial('Proportion Legs Length', '/Base', 'Legs', 'Modifier/Shape', { value: 0.5 }),
  dial('Proportion Foot Length', '/Base', 'Feet'),
  dial('Proportion Height', '/Full Body/Base', 'Actor'),
  dial('Madison 9', '/People/Feminine', 'Actor', 'Modifier/Pose'),
  dial('Asymmetry Nose Base Twist', '/Base', 'Nose'),
  dial('Corrective', '/Hidden/Base Correctives', '', 'Modifier/Corrective', { hidden: true, value: 1 }),
]

describe('morphTabs', () => {
  it('lists the tabs with dials, sections in reading order, and what is changed', () => {
    const tabs = morphTabs(channels, none)
    expect(tabs.map((t) => t.tab)).toEqual(['character', 'body', 'face'])
    const body = tabs[1]
    expect(body.sections.map((s) => s.section)).toEqual(['Overall', 'Legs', 'Feet'])
    expect(body.count).toBe(3)
    expect(body.changed).toBe(1)
    expect(body.sections[1].changed).toBe(1)
    expect(tabs[2].changed).toBe(0)
  })

  it('counts a dial something else drives as changed', () => {
    const tabs = morphTabs(channels, (n) => (n === 'Madison_9' ? 1 : 0))
    expect(tabs[0].changed).toBe(1)
  })
})

describe('morphRows', () => {
  const names = (rows: ReturnType<typeof morphRows>) => rows.map((r) => (r.kind === 'group' ? `# ${r.group}` : r.ch.label))

  it("lists one tab's sections in order, A to Z within them", () => {
    expect(names(morphRows(channels, none, { filter: '', onlyActive: false, tab: 'body' }))).toEqual(['# Overall', 'Proportion Height', '# Legs', 'Proportion Legs Length', '# Feet', 'Proportion Foot Length'])
  })

  it('lists one section when one is picked', () => {
    expect(names(morphRows(channels, none, { filter: '', onlyActive: false, tab: 'body', section: 'Feet' }))).toEqual(['# Feet', 'Proportion Foot Length'])
  })

  it('looks across every tab for a search, Changed and Favourites, saying where each dial is', () => {
    expect(names(morphRows(channels, none, { filter: 'nose', onlyActive: false, tab: 'body' }))).toEqual(['# Face · Nose', 'Asymmetry Nose Base Twist'])
    expect(names(morphRows(channels, none, { filter: '', onlyActive: true, tab: 'face' }))).toEqual(['# Body · Legs', 'Proportion Legs Length'])
    expect(names(morphRows(channels, none, { filter: '', onlyActive: false, show: 'favorites', favorites: ['Madison_9'], tab: 'body' }))).toEqual(['# Character · Whole character', 'Madison 9'])
  })

  it('keeps a hidden dial out of every view, and recent in the order they changed', () => {
    expect(names(morphRows(channels, none, { filter: 'corrective', onlyActive: false }))).toEqual([])
    expect(names(morphRows(channels, none, { filter: '', onlyActive: false, show: 'recent', recent: ['Proportion_Height', 'Madison_9', 'Corrective'], tab: 'body' }))).toEqual(['# Recent', 'Proportion Height', 'Madison 9'])
  })
})

describe('morph rows, whatever the tab', () => {
  const ch = (name: string, group: string, value = 0, hidden = false): MorphChannel => ({ name, label: name.toUpperCase(), group, value, min: 0, max: 1, hidden })
  const channels = [ch('jaw', 'Head'), ch('nose', 'Head', 0.4), ch('chest', 'Body'), ch('corrective', 'Driven', 0, true), ch('brow', 'Head')]
  const dials = (rows: ReturnType<typeof morphRows>) => rows.flatMap((r) => (r.kind === 'morph' ? [r.ch.name] : []))
  const names = (rows: ReturnType<typeof morphRows>) => rows.map((r) => (r.kind === 'group' ? `# ${r.count}` : r.ch.name))

  it('filters on label or name, and on what is dialled or driven', () => {
    expect(dials(morphRows(channels, none, { filter: ' NO ', onlyActive: false }))).toEqual(['nose'])
    expect(dials(morphRows(channels, none, { filter: 'cheS', onlyActive: false }))).toEqual(['chest'])
    const active = morphRows(channels, (n) => (n === 'chest' ? 0.7 : 0), { filter: '', onlyActive: true })
    expect(dials(active).sort()).toEqual(['chest', 'nose'])
  })

  it('finds every match, however many there are', () => {
    const many = Array.from({ length: 2000 }, (_, i) => ch(`Brow${i}`, 'Head'))
    expect(morphRows(many, none, { filter: 'brow', onlyActive: false })).toHaveLength(2001)
  })

  it('leaves a long list to be windowed: a screenful of rows, not thousands', () => {
    const many = Array.from({ length: 5000 }, (_, i) => ch(`m${i}`, 'Head'))
    const rows = morphRows(many, none, { filter: '', onlyActive: false })
    const w = gridWindow(rows.length, 1, 32, 3200, 640)
    expect(w.end - w.start).toBeLessThan(40)
    expect(w.before).toBe(w.start * 32)
    expect(w.before + (w.end - w.start) * 32 + w.after).toBe(rows.length * 32)
  })

  it('lists the starred dials the figure has', () => {
    const rows = morphRows(channels, none, { filter: '', onlyActive: false, show: 'favorites', favorites: ['chest', 'brow', 'otherFiguresDial'] })
    expect(dials(rows).sort()).toEqual(['brow', 'chest'])
  })

  it('lists the recent dials in the order they were changed, through the filter, never a hidden one', () => {
    const recent = ['brow', 'corrective', 'gone', 'jaw', 'nose']
    expect(names(morphRows(channels, none, { filter: '', onlyActive: false, show: 'recent', recent }))).toEqual(['# 3', 'brow', 'jaw', 'nose'])
    expect(names(morphRows(channels, none, { filter: 'o', onlyActive: true, show: 'recent', recent }))).toEqual(['# 1', 'nose'])
    expect(morphRows(channels, none, { filter: '', onlyActive: false, show: 'recent', recent: [] })).toEqual([])
  })

  it('puts what was just changed first, once, and keeps the list short', () => {
    expect(pushRecentMorphs(['a', 'b', 'c'], ['c', 'd'])).toEqual(['d', 'c', 'a', 'b'])
    expect(pushRecentMorphs(['a'], ['a', 'a'])).toEqual(['a'])
    expect(pushRecentMorphs(Array.from({ length: 30 }, (_, i) => `m${i}`), ['new'], 24)).toHaveLength(24)
  })

  it('stars and unstars', () => {
    expect(toggleFavorite(['a'], 'b')).toEqual(['a', 'b'])
    expect(toggleFavorite(['a', 'b'], 'a')).toEqual(['b'])
  })
})
