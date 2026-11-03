// The morph panel's list: dials sorted into a character editor's tabs from what their files say of
// them, using real Genesis 9 values.

import { describe, expect, it } from 'vitest'
import { MORPH_TINY_CM, changed, changedSet, changedShapeSliders, dialIsWeak, dialLabel, dialReason, dialStrength, keepDials, listedInBrowse, morphRowKey, morphRows, morphTabs, placeOf, pushRecentMorphs, scrollShift, toggleFavorite, type MorphChannel, type MorphReach, type MorphRow, type TopicDial, type TopicDials } from '../src/lib/morphList'
import { gridWindow } from '../src/components/virtualGrid'
import { mergePatch } from '../src/lib/native/props'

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
    expect(placeOf(dial('Smile 01', '/Pose Controls/Head/Expressions/Z All Smiles Expressions/Full', '', 'Modifier/Pose'))).toEqual({ tab: 'expression', section: 'Z All Smiles', pack: true })
    expect(placeOf(dial('Misfit 01', '/Pose Controls/Head/Expressions 9/Misfit Expressions 9', '', 'Modifier/Pose'))).toEqual({ tab: 'expression', section: 'Misfit', pack: true })
    // the folder itself holds no product
    expect(placeOf(dial('Smile', '/Pose Controls/Head/Expressions', '', 'Modifier/Pose'))).toEqual({ tab: 'expression', section: 'Expressions' })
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

  it('lists one section when one is picked, with no heading to say so again', () => {
    expect(names(morphRows(channels, none, { filter: '', onlyActive: false, tab: 'body', section: 'Feet' }))).toEqual(['Proportion Foot Length'])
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

describe('what a dial can do', () => {
  const reach = (over: Partial<MorphReach> = {}): MorphReach => ({ cm: 0, deg: 0, morphs: 0, bones: 0, scales: 0, ...over })
  const of = (r?: Partial<MorphReach>, over: Partial<MorphChannel> = {}) => dial('Dial', '/Base', 'Legs', 'Modifier/Shape', { reach: r ? reach(r) : undefined, ...over })

  it('holds a tiny dial to under 0.2 cm', () => {
    expect(MORPH_TINY_CM).toBe(0.2)
    expect(dialStrength(of({ cm: 0.199, morphs: 1 }))).toBe('tiny')
    expect(dialStrength(of({ cm: 0.2, morphs: 1 }))).toBe('ok')
    expect(dialStrength(of({ cm: 0.001, morphs: 1 }))).toBe('tiny')
  })

  it('never calls what moves a joint tiny', () => {
    expect(dialStrength(of({ cm: 0.05, deg: 24, morphs: 1, bones: 1 }))).toBe('ok')
    expect(dialStrength(of({ deg: 0.5 }))).toBe('ok')
    // a bone moved or scaled has no number of its own: Height's scale is one of these
    expect(dialStrength(of({ cm: 0.05, bones: 2 }))).toBe('ok')
  })

  it('tells a dial that reaches nothing from one that needs another', () => {
    expect(dialStrength(of({}))).toBe('none')
    expect(dialStrength(of({ scales: 10 }))).toBe('works-with-others')
    expect(dialStrength(of({ morphs: 1 }))).toBe('works-with-others')
  })

  it("doesn't guess: no reach is unknown, unless its file was read and held nothing", () => {
    expect(dialStrength(of())).toBe('unknown')
    expect(dialStrength(of(undefined, { inert: true }))).toBe('none')
    // others can read an empty file
    expect(dialStrength(of({ scales: 2 }, { inert: true }))).toBe('works-with-others')
  })

  it("counts a worn item's copy, which reach doesn't measure", () => {
    expect(dialStrength(of({}, { items: ['Genesis 9 Eyelashes'] }))).toBe('ok')
    expect(dialStrength(of(undefined, { items: ['Genesis 9 Eyelashes'], inert: true }))).toBe('ok')
  })

  it('counts a general body slider as working, whatever it says', () => {
    expect(dialStrength(dial('Waist', '', 'Waist', 'Modifier/FvShape'))).toBe('ok')
    expect(dialStrength(dial('Waist', '', 'Waist', 'Modifier/FvShape', { reach: reach() }))).toBe('ok')
  })

  it('dims a tiny dial and one that moves nothing, and no other', () => {
    expect(dialIsWeak(of({ cm: 0.1, morphs: 1 }))).toBe(true)
    expect(dialIsWeak(of({}))).toBe(true)
    expect(dialIsWeak(of({ scales: 3 }))).toBe(false)
    expect(dialIsWeak(of({ cm: 3, morphs: 1 }))).toBe(false)
    expect(dialIsWeak(of())).toBe(false)
  })

  it('says what it does in words', () => {
    expect(dialReason(of({ cm: 0.3, morphs: 1 }))).toBe('Moves up to 0.3 cm across its range')
    expect(dialReason(of({ cm: 12.4, morphs: 1 }))).toBe('Moves up to 12 cm across its range')
    expect(dialReason(of({ cm: 0.04, morphs: 1 }))).toBe('Moves under 0.1 cm across its range')
    expect(dialReason(of({ cm: 3, deg: 24, morphs: 1, bones: 1 }))).toBe('Turns joints up to 24°')
    expect(dialReason(of({ cm: 0.05, bones: 2 }))).toBe('Moves or scales 2 bones')
    expect(dialReason(of({ scales: 10 }))).toBe('Scales 10 other morphs: no effect alone')
    expect(dialReason(of({ scales: 1 }))).toBe('Scales 1 other morph: no effect alone')
    expect(dialReason(of({ morphs: 2 }))).toBe('Works with other dials on 2 morphs: no effect alone')
    expect(dialReason(of({}, { items: ['Genesis 9 Eyelashes'] }))).toBe('Moves Genesis 9 Eyelashes')
    expect(dialReason(of({ cm: 0.05, morphs: 1 }, { items: ['Genesis 9 Mouth'] }))).toBe('Moves Genesis 9 Mouth')
    expect(dialReason(of({ cm: 3, morphs: 1 }, { items: ['Shirt'] }))).toBe('Moves up to 3.0 cm across its range')
    expect(dialReason(of({}))).toBe('Moves nothing on this figure')
    expect(dialReason(of(undefined, { inert: true }))).toBe('Moves nothing on this figure')
    expect(dialReason(of())).toBeNull()
    expect(dialReason(dial('Waist', '', 'Waist', 'Modifier/FvShape', { items: ['Shirt'] }))).toBeNull()
  })
})

describe('a changed dial', () => {
  const at = (value: number, rest?: number): MorphChannel => dial('Switch', '/Base', 'Legs', 'Modifier/Shape', { value, rest })

  it('is one away from its default, not from 0', () => {
    expect(changed(at(1, 1), () => 1)).toBe(false)
    expect(changed(at(0, 1), () => 0)).toBe(true)
    expect(changed(at(0), none)).toBe(false)
    expect(changed(at(0.5), () => 0.5)).toBe(true)
  })

  it('is one driven away from its default, though its own dial stands there', () => {
    expect(changed(at(0), () => 0.7)).toBe(true)
    expect(changed(at(1, 1), () => 0.4)).toBe(true)
  })
})

describe('browsing a tab', () => {
  const reach = (over: Partial<MorphReach> = {}): MorphReach => ({ cm: 0, deg: 0, morphs: 0, bones: 0, scales: 0, ...over })
  const shape = (label: string, over: Partial<MorphChannel>) => dial(label, '/Base', 'Legs', 'Modifier/Shape', over)
  const dials = (rows: ReturnType<typeof morphRows>) => rows.flatMap((r) => (r.kind === 'morph' ? [r.ch.label] : []))
  const legs = [shape('Dead', { reach: reach() }), shape('Tiny', { reach: reach({ cm: 0.1, morphs: 1 }) }), shape('Gate', { reach: reach({ scales: 4 }) }), shape('Long', { reach: reach({ cm: 3, morphs: 1 }) }), shape('Untold', {})]
  const browse = { filter: '', onlyActive: false, tab: 'body' as const }

  it('leaves out a dial that does little until Show all, and lists what nobody has told of', () => {
    expect(dials(morphRows(legs, none, browse))).toEqual(['Long', 'Untold'])
    expect(dials(morphRows(legs, none, { ...browse, showAll: true }))).toEqual(['Dead', 'Gate', 'Long', 'Tiny', 'Untold'])
  })

  it('keeps a weak dial listed, and its tab and section, while it is changed', () => {
    const channels = [shape('Dead', { reach: reach(), value: 0.5 }), dial('Other', '/Base', 'Feet', 'Modifier/Shape', { reach: reach() }), dial('Nose', '/Base', 'Nose', 'Modifier/Shape', { reach: reach({ cm: 2, morphs: 1 }) })]
    expect(dials(morphRows(channels, none, browse))).toEqual(['Dead'])
    const tabs = morphTabs(channels, none)
    expect(tabs.map((t) => t.tab)).toEqual(['body', 'face'])
    expect(tabs[0].sections.map((s) => s.section)).toEqual(['Legs'])
    expect(tabs[0]).toMatchObject({ count: 1, changed: 1, hidden: 1 })
    // moved by what drives it, its dial still at 0
    expect(dials(morphRows([shape('Dead', { reach: reach() })], (n) => (n === 'Dead' ? 0.3 : 0), browse))).toEqual(['Dead'])
  })

  it('says which tabs and sections hold what it leaves out, and drops those with nothing listed', () => {
    const channels = [...legs, dial('Dead Foot', '/Base', 'Feet', 'Modifier/Shape', { reach: reach() }), dial('Dead Nose', '/Base', 'Nose', 'Modifier/Shape', { reach: reach() })]
    const tabs = morphTabs(channels, none)
    expect(tabs.map((t) => t.tab)).toEqual(['body'])
    expect(tabs[0].sections).toEqual([{ section: 'Legs', count: 2, changed: 0, hidden: 3 }])
    expect(tabs[0]).toMatchObject({ count: 2, hidden: 4 })
    const all = morphTabs(channels, none, { showAll: true })
    expect(all.map((t) => t.tab)).toEqual(['body', 'face'])
    expect(all[0]).toMatchObject({ count: 6, hidden: 0 })
    expect(all[0].sections.map((s) => s.section)).toEqual(['Legs', 'Feet'])
  })

  it('counts what Show all would add, Show all or not', () => {
    expect(legs.filter((c) => !listedInBrowse(c, none)).map((c) => c.label)).toEqual(['Dead', 'Tiny', 'Gate'])
  })

  it('always lists a general body slider', () => {
    const slider = dial('Waist', '', 'Waist', 'Modifier/FvShape', { min: -1, max: 1, reach: reach() })
    expect(dials(morphRows([slider], none, { ...browse, tab: 'shape' }))).toEqual(['Waist'])
    expect(morphTabs([slider], none).map((t) => t.tab)).toEqual(['shape'])
    expect(changed(slider, none)).toBe(false)
  })

  it('never thins a search, Changed, Favourites or Recent', () => {
    const moved = [...legs, shape('Tiny Moved', { value: 0.4, reach: reach({ cm: 0.1, morphs: 1 }) })]
    expect(dials(morphRows(legs, none, { ...browse, filter: 'dead' }))).toEqual(['Dead'])
    expect(dials(morphRows(moved, none, { ...browse, onlyActive: true }))).toEqual(['Tiny Moved'])
    expect(dials(morphRows(legs, none, { ...browse, show: 'favorites', favorites: ['Dead', 'Tiny'] }))).toEqual(['Dead', 'Tiny'])
    expect(dials(morphRows(legs, none, { ...browse, show: 'recent', recent: ['Gate', 'Dead'] }))).toEqual(['Gate', 'Dead'])
  })

  it('leaves the Character tab to the same rule and no other', () => {
    const channels = [dial('Madison 9', '/People/Feminine', 'Actor', 'Modifier/Pose', { reach: reach({ cm: 9, morphs: 4 }) }), dial('Madison 9 Body HD Details', '/People/Feminine', 'Actor', 'Modifier/Shape', { reach: reach() })]
    expect(dials(morphRows(channels, none, { ...browse, tab: 'character' }))).toEqual(['Madison 9'])
    expect(dials(morphRows(channels, none, { ...browse, tab: 'character', showAll: true }))).toEqual(['Madison 9', 'Madison 9 Body HD Details'])
  })

  it("doesn't take a dial away under the pointer: what was moved in this view stays", () => {
    const back = shape('Dead', { reach: reach() })
    const held = new Set(['Dead'])
    expect(dials(morphRows([back], none, browse))).toEqual([])
    expect(dials(morphRows([back], none, { ...browse, held }))).toEqual(['Dead'])
    expect(morphTabs([back], none, { held }).map((t) => t.tab)).toEqual(['body'])
    expect(listedInBrowse(back, none, held)).toBe(true)
  })
})

describe('expression packs', () => {
  const reach = (over: Partial<MorphReach> = {}): MorphReach => ({ cm: 0, deg: 0, morphs: 0, bones: 0, scales: 0, ...over })
  const big = reach({ cm: 2, morphs: 1 })
  const pack = (label: string, over: Partial<MorphChannel> = {}) => dial(label, '/Pose Controls/Head/Expressions/Misfit Expressions', '', 'Modifier/Pose', { reach: big, ...over })
  const channels = [pack('Misfit 01'), pack('Misfit 02', { value: 0.5 }), pack('Misfit 03'), dial('Sneer', '/Pose Controls/Head/Nose', '', 'Modifier/Pose', { reach: big })]
  const all = { filter: '', onlyActive: false, tab: 'expression' as const }
  const names = (rows: ReturnType<typeof morphRows>) => rows.map((r) => (r.kind === 'group' ? `# ${r.group} ${r.count}${r.open === undefined ? '' : r.open ? ' open' : ' shut'}` : r.ch.label))

  it('fold in the All view, with a count, and list only their changed dials', () => {
    expect(names(morphRows(channels, none, all))).toEqual(['# Nose 1', 'Sneer', '# Misfit 3 shut', 'Misfit 02'])
  })

  it('open when the heading is clicked', () => {
    expect(names(morphRows(channels, none, { ...all, expanded: ['Misfit'] }))).toEqual(['# Nose 1', 'Sneer', '# Misfit 3 open', 'Misfit 01', 'Misfit 02', 'Misfit 03'])
  })

  it('show in full when picked, in a search, and under Changed', () => {
    expect(names(morphRows(channels, none, { ...all, section: 'Misfit' }))).toEqual(['Misfit 01', 'Misfit 02', 'Misfit 03'])
    expect(names(morphRows(channels, none, { ...all, filter: 'misfit' }))).toEqual(['# Expression · Misfit 3', 'Misfit 01', 'Misfit 02', 'Misfit 03'])
    expect(names(morphRows(channels, none, { ...all, onlyActive: true }))).toEqual(['# Expression · Misfit 1', 'Misfit 02'])
  })

  it('count only what they would list, and go when that is nothing', () => {
    const weak = [pack('Misfit 01'), pack('Misfit 02', { reach: reach() }), dial('Dead 01', '/Pose Controls/Head/Expressions 9/Dead Expressions 9', '', 'Modifier/Pose', { reach: reach() })]
    expect(names(morphRows(weak, none, all))).toEqual(['# Misfit 1 shut'])
    expect(names(morphRows(weak, none, { ...all, showAll: true }))).toEqual(['# Dead 1 shut', '# Misfit 2 shut'])
  })

  it('stay as they are while one of their dials is taken back to its default', () => {
    const rows = morphRows(channels.map((c) => ({ ...c, value: 0 })), none, { ...all, held: new Set(['Misfit_02']) })
    expect(names(rows)).toEqual(['# Nose 1', 'Sneer', '# Misfit 3 shut', 'Misfit 02'])
  })

  it('leave any tab but Expression alone', () => {
    const face = morphRows([dial('Asymmetry Nose Base Twist', '/Base', 'Nose', 'Modifier/Shape', { reach: big })], none, { ...all, tab: 'face' })
    expect(face[0]).toEqual({ kind: 'group', group: 'Nose', count: 1 })
  })
})

describe('when rows come or go under a list scrolled down', () => {
  const ROW = 32
  const VIEW = 320
  const row = (name: string): MorphRow => ({ kind: 'morph', ch: dial(name, '/Base', 'Legs') })
  const rows = (...names: string[]) => names.map(row)
  const allRows = rows(...Array.from({ length: 100 }, (_, i) => `m${i}`))
  // every third row of the first fifty goes
  const fewer = allRows.filter((_, i) => i >= 50 || i % 3 !== 0)
  const nameAt = (list: readonly MorphRow[], i: number) => morphRowKey(list[i])

  it('keeps the first row in view where it is', () => {
    const top = 40 * ROW
    const shift = scrollShift(allRows, fewer, top, VIEW, ROW)
    expect(shift).toBe(-14 * ROW)
    expect(nameAt(fewer, (top + shift) / ROW)).toBe('m40')
  })

  it('takes the next row that stays when that one goes', () => {
    const shift = scrollShift(allRows, fewer, 42 * ROW, VIEW, ROW)
    expect(nameAt(fewer, 43 + shift / ROW)).toBe('m43')
  })

  it('holds the dial being dragged when it is in view, not when it has scrolled away', () => {
    const shift = scrollShift(allRows, fewer, 40 * ROW, VIEW, ROW, 'm47')
    expect(nameAt(fewer, 47 + shift / ROW)).toBe('m47')
    expect(scrollShift(allRows, fewer, 40 * ROW, VIEW, ROW, 'm99')).toBe(scrollShift(allRows, fewer, 40 * ROW, VIEW, ROW))
  })

  it('stays put for what changes below the view, and with nothing in common', () => {
    expect(scrollShift(allRows, allRows, 40 * ROW, VIEW, ROW)).toBe(0)
    expect(scrollShift(allRows, allRows.slice(0, 60), 40 * ROW, VIEW, ROW)).toBe(0)
    expect(scrollShift(allRows, rows('other'), 40 * ROW, VIEW, ROW)).toBe(0)
    expect(scrollShift(allRows, [], 40 * ROW, VIEW, ROW)).toBe(0)
    expect(scrollShift([], allRows, 40 * ROW, VIEW, ROW)).toBe(0)
    expect(scrollShift(allRows, allRows, 500 * ROW, VIEW, ROW)).toBe(0)
  })

  it('reads a list that starts below the viewport from its first row', () => {
    expect(scrollShift(allRows, allRows.slice(1), -100, VIEW, ROW)).toBe(-ROW)
  })

  it('moves back down when rows return', () => {
    expect(scrollShift(fewer, allRows, 26 * ROW, VIEW, ROW)).toBe(14 * ROW)
  })

  it('knows a heading from a dial of its name', () => {
    expect(morphRowKey({ kind: 'group', group: 'm0', count: 1 })).toBe('#m0')
    expect(morphRowKey(row('m0'))).toBe('m0')
  })

  // the audit lands in the middle of a drag: the dial stays listed, in place, and among the rows rendered
  it('keeps a dragged dial rendered when the audit hides the weak dials above it', () => {
    const weak = Array.from({ length: 300 }, (_, i) => dial(`Weak ${String(i).padStart(3, '0')}`, '/Full Body/Base', 'Legs'))
    const strong = dial('Zed', '/Full Body/Base', 'Legs')
    const opts = { filter: '', onlyActive: false, tab: 'body' as const, held: new Set([strong.name]) }
    const before = morphRows([...weak, strong], none, opts)
    const after = morphRows([...weak.map((c) => ({ ...c, reach: { cm: 0, deg: 0, morphs: 0, bones: 0, scales: 0 } })), strong], none, opts)
    expect(after).toHaveLength(2)

    const at = before.findIndex((r) => morphRowKey(r) === strong.name)
    const top = (at - 5) * ROW
    const rendered = (list: readonly MorphRow[], viewTop: number) => {
      const win = gridWindow(list.length, 1, ROW, viewTop, VIEW, 4)
      return list.slice(win.start, win.end).map(morphRowKey)
    }
    expect(rendered(after, top)).not.toContain(strong.name)
    expect(rendered(after, top + scrollShift(before, after, top, VIEW, ROW, strong.name))).toContain(strong.name)
  })
})

describe('keepDials', () => {
  const dial = (order: number, extra: Partial<TopicDial> = {}): TopicDial => ({ label: `D${order}`, group: 'G', value: 0, min: 0, max: 1, weight: 0, order, ...extra })
  const topic: TopicDials = { B: dial(1), A: dial(0, { helper: true }), C: dial(2) }

  it('lists the dials in the order the topic gives them', () => {
    const d = keepDials(null, topic)
    expect(d.channels.map((c) => c.name)).toEqual(['A', 'B', 'C'])
    expect(d.channels[0].hidden).toBe(true)
    expect(d.byName.get('C')).toBe(d.channels[2])
  })

  it("keeps the list through a drag's patches, its values brought up to them", () => {
    const d = keepDials(null, topic)
    const moved = mergePatch(topic as never, { B: { value: 0.4, weight: 0.4 } } as never) as unknown as TopicDials
    const kept = keepDials(d, moved)
    expect(kept).toBe(d)
    expect(kept.byName.get('B')!.value).toBe(0.4)
    expect(kept.live).toBe(moved)
    // a weight alone moving (a driver's) keeps it too
    expect(keepDials(kept, mergePatch(moved as never, { C: { weight: 0.2 } } as never) as unknown as TopicDials)).toBe(d)
  })

  it('lists the dials again when anything but values and weights changed, or dials came or went', () => {
    const d = keepDials(null, topic)
    for (const patch of [{ B: { label: 'Bee' } }, { B: { reach: { cm: 1, deg: 0, morphs: 1, bones: 0, scales: 0 } } }, { D: dial(3) }, { C: null }, { A: { order: 5 } }]) {
      const next = keepDials(d, mergePatch(topic as never, patch as never) as unknown as TopicDials)
      expect(next).not.toBe(d)
    }
    const relabelled = keepDials(d, mergePatch(topic as never, { B: { label: 'Bee' } } as never) as unknown as TopicDials)
    expect(relabelled.byName.get('B')!.label).toBe('Bee')
  })
})

describe('changedSet', () => {
  const ch = (name: string, value: number, rest = 0): MorphChannel => ({ name, label: name, group: 'G', value, min: 0, max: 1, rest })
  it('is the same set while the same dials are changed, whatever their values', () => {
    const none = new Set<string>()
    const a = changedSet(none, [ch('A', 0.2), ch('B', 0)], () => 0)
    expect([...a]).toEqual(['A'])
    expect(changedSet(a, [ch('A', 0.7), ch('B', 0)], () => 0)).toBe(a)
    // B applied away from its rest through what drives it
    expect([...changedSet(a, [ch('A', 0.7), ch('B', 0)], (n) => (n === 'B' ? 0.1 : 0))]).toEqual(['A', 'B'])
    expect(changedSet(a, [ch('A', 0), ch('B', 0)], () => 0).size).toBe(0)
  })
})
