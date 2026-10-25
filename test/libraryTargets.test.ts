// What a file's body says decides where it goes: the item folder a color and its piece share, the
// figure surfaces a skin preset sets, and the presentation of the asset a loose wearable loads.
// The paths and facts are the ones the installed library holds (pnpm library:audit).

import { describe, expect, it } from 'vitest'
import type { AssetPackage, DsfFacts, DufFacts } from '../src/lib/ipc'
import { classify, type FileInfo } from '../src/lib/libraryKinds'
import { buildLibrary, type LibraryFile } from '../src/lib/libraryProducts'
import { figureMaterialSub, figurePart, itemFolder, targetOf } from '../src/lib/libraryTargets'
import { fileFits } from '../src/lib/libraryFigures'

const pkg = (id: string, name: string): AssetPackage => ({ id, name, sku: null, source: '', installedAt: '', fileCount: 1, image: null, bytes: 0, items: [] })

function file(rel: string, duf: DufFacts, extra: Partial<FileInfo> = {}, pack?: AssetPackage): LibraryFile {
  return { rel, name: rel.split('/').pop()!.replace(/\.duf$/i, ''), duf, dufType: extra.meta ? undefined : duf.ty, source: 'installed', thumb: null, pkg: pack ?? null, ...extra }
}

describe('targets', () => {
  it('knows the base figure from the clothing DAZ ships beside it', () => {
    expect(figurePart('data/DAZ 3D/Genesis 9/Base/Genesis9.dsf')).toBe('figure')
    expect(figurePart('data/DAZ 3D/Genesis 8/Female 8_1/Genesis8_1Female.dsf')).toBe('figure')
    expect(figurePart('data/Daz 3D/Genesis 9/Genesis 9 Eyes/UV Sets/Daz 3D/Base/default.dsf')).toBe('eyes')
    expect(figurePart('data/DAZ 3D/Genesis 8/Female Eyelashes/Female Eyelashes.dsf')).toBe('lashes')
    expect(figurePart('data/DAZ 3D/Genesis 9 Starter Essentials/G9 Base Shirt/G9BaseShirt.dsf')).toBeNull()
    expect(figurePart('data/V8 Infinite/Legging/Legging.dsf')).toBeNull()
  })

  it('puts an item and its UV sets and morphs in one folder', () => {
    expect(itemFolder("data/V8 Infinite/2000' Legging/2000' Legging/2000' Legging_12597.dsf")).toBe("data/v8 infinite/2000' legging/2000' legging")
    expect(itemFolder("data/V8 Infinite/2000' Legging/2000' Legging/UV Sets/V8/Base/default.dsf")).toBe("data/v8 infinite/2000' legging/2000' legging")
    expect(itemFolder('data/Vendor/Top/Morphs/Vendor/Base/Fit.dsf')).toBe('data/vendor/top')
  })

  it('leaves the figure and the shaders out of the folders', () => {
    const t = targetOf({ refs: ['data/Daz 3D/Genesis 9/Genesis 9 Eyes/UV Sets/Daz 3D/Base/default.dsf', 'data/Daz 3D/Built-in Content/Daz Iray PBRSkin/PBRSkin.dsf'] })
    expect(t).toEqual({ folders: [], figureOnly: true, parts: ['eyes'] })
  })

  it('names the skin chip from the surfaces a figure preset sets', () => {
    const g9uv = ['data/Daz 3D/Genesis 9/Base/UV Sets/Daz 3D/Base/Base Multi UDIM.dsf']
    expect(figureMaterialSub({ ty: 'preset_material', refs: g9uv, surfaces: ['fingernails', 'toenails'] })).toBe('Nails')
    // a G8 preset with no references still sets surfaces no garment has
    expect(figureMaterialSub({ ty: 'preset_material', surfaces: ['lips'] })).toBe('Lips')
    expect(figureMaterialSub({ ty: 'preset_material', surfaces: ['eye left', 'eye right', 'eyemoisture left', 'eyemoisture right'] })).toBe('Eyes')
    expect(figureMaterialSub({ ty: 'preset_material', surfaces: ['5_Iris', '5_Pupil', '5_Sclera'] })).toBe('Eyes')
    expect(figureMaterialSub({ ty: 'preset_material', refs: g9uv, surfaces: ['body', 'head', 'arms', 'legs'] })).toBe('Skin')
    // a hierarchical lash preset addresses the figure's lashes by node
    expect(figureMaterialSub({ ty: 'preset_hierarchical_material', refs: ['data/Daz 3D/Genesis 9/Genesis 9 Eyelashes/UV Sets/Daz 3D/Base/default.dsf'], nodes: ['genesis9', 'genesis9eyelashes'] })).toBe('Eyelashes')
    // "Body" and "Legs" alone could be a bodysuit's, and a garment's UV set is an item of its own
    expect(figureMaterialSub({ ty: 'preset_material', surfaces: ['body', 'legs'] })).toBe('')
    expect(figureMaterialSub({ ty: 'preset_material', refs: ['data/V/Suit/UV Sets/V/Base/default.dsf'], surfaces: ['body'] })).toBe('')
  })
})

describe('classify from the body', () => {
  it('sends nails and eye colors to Skin, not to the character as loose colors', () => {
    const nails = file('People/Genesis 9/Characters/Addy/Addy Nadine/Materials/Addy Nadine Nails/Addy Nadine French Nails.duf', {
      ty: 'preset_material',
      refs: ['data/Daz 3D/Genesis 9/Base/UV Sets/Daz 3D/Base/Base Multi UDIM.dsf'],
      surfaces: ['fingernails', 'toenails'],
    })
    expect(classify(nails)).toMatchObject({ kind: 'skin', sub: 'Nails', foldable: false, source: 'surfaces' })
  })

  it('takes a loose wearable’s slot from the asset it loads when its name says nothing', () => {
    const briefs = file('People/Genesis/Clothing/K4 Basic Wear/K4 Basic.duf', { ty: 'wearable', refs: ['data/K4/Basic/Briefs.dsf'] }, { dsf: { ty: 'Follower/Wardrobe/Pant' } })
    expect(classify(briefs)).toMatchObject({ kind: 'bottoms', source: 'dsf' })
    // a name that says what it is beats a vendor's generic type
    const tiara = file('People/Genesis 9/Clothing/LJ/LJ_Tiara.duf', { ty: 'wearable', refs: ['data/LJ/Tiara/Tiara.dsf'] }, { dsf: { ty: 'Prop' } })
    expect(classify(tiara).kind).toBe('headwear')
    // an "!All" preset loads several items: the one it names most is not what it is
    const all = file('People/Genesis 9/Clothing/WoouK/WUK JK Style Uniform/WUK JK Style Uniform!!!-All for G9.duf', { ty: 'wearable', refs: ['data/WUK/JK/Socks/Socks.dsf', 'data/WUK/JK/Shirt/Shirt.dsf'] }, { dsf: { ty: 'Follower/Wardrobe/Footwear' } as DsfFacts })
    expect(classify(all).kind).toBe('outfits')
  })

  it('trusts a wearable that loads its own geometry over metadata calling it a material', () => {
    const dress = file(
      'People/Genesis 9/Clothing/OOT Sophisticated Collar Dress/Sophisticated Collar Dress.duf',
      { ty: 'wearable', refs: ['data/outoftouch/Sophisticated Collar Dress/Sophisticated Collar Dress/SophisticatedCollarDress_8784.dsf'] },
      { meta: { contentType: 'Preset/Materials/MDL', categories: ['/Default/Materials/Iray/Wardrobe'] } },
    )
    expect(classify(dress)).toMatchObject({ kind: 'fullbody', foldable: false })
  })

  it('fits what the asset was made for, or the figure it refers to', () => {
    expect(fileFits({ rel: 'Clothing/V/Boot.duf', name: 'Boot', dsf: { preferredBase: '/Genesis 9/Base' } })).toEqual([{ gen: 'g9' }])
    expect(fileFits({ rel: 'Materials/V/Red.duf', name: 'Red', duf: { refs: ['data/DAZ 3D/Genesis 8/Female 8_1/UV Sets/DAZ 3D/Base/default.dsf'] } })).toEqual([{ gen: 'g81', gender: 'female' }])
  })
})

describe('colors by item folder', () => {
  const legging = "data/V8 Infinite/2000' Legging/2000' Legging"
  const pack = pkg('legging', '2000 Legging for G8F and G8.1F')

  it('links a loose wearable’s colors through the UV set they share, whatever they are named', () => {
    const files = [
      file(`People/Genesis 8 Female/Clothing/V8 Infinite/2000' Legging/2000' Legging.duf`, { ty: 'wearable', refs: [`${legging}/2000' Legging_12597.dsf`, `${legging}/UV Sets/V8/Base/default.dsf`] }, {}, pack),
      file(`People/Genesis 8 Female/Clothing/V8 Infinite/2000' Legging/Black.duf`, { ty: 'preset_material', refs: [`${legging}/UV Sets/V8/Base/default.dsf`], surfaces: ['legging', 'edges'] }, {}, pack),
      file(`People/Genesis 8 Female/Clothing/V8 Infinite/2000' Legging/Orange And Black.duf`, { ty: 'preset_material', refs: [`${legging}/UV Sets/V8/Base/default.dsf`], surfaces: ['legging'] }, {}, pack),
    ]
    const [product] = buildLibrary(files).products
    const piece = product.items.find((i) => i.role === 'piece')!
    expect(piece.kind).toBe('bottoms')
    expect(piece.variants.map((v) => [v.name, v.link])).toEqual([['Black', 'folder'], ['Orange And Black', 'folder']])
    expect(product.colors).toHaveLength(0)
  })

  it('puts an outfit color on the piece that loads every item it names, and a shared one on the set', () => {
    const v = 'data/Vendor/Set'
    const set = pkg('set', 'Set')
    const files = [
      file('People/Genesis 9/Clothing/Vendor/Set/Set !All.duf', { ty: 'wearable', refs: [`${v}/Top/Top.dsf`, `${v}/Pants/Pants.dsf`] }, {}, set),
      file('People/Genesis 9/Clothing/Vendor/Set/Set Top.duf', { ty: 'wearable', refs: [`${v}/Top/Top.dsf`] }, {}, set),
      file('People/Genesis 9/Clothing/Vendor/Set/Set Pants.duf', { ty: 'wearable', refs: [`${v}/Pants/Pants.dsf`] }, {}, set),
      file('People/Genesis 9/Clothing/Vendor/Set/Materials/Top Red.duf', { ty: 'preset_material', refs: [`${v}/Top/UV Sets/V/Base/default.dsf`] }, {}, set),
      file('People/Genesis 9/Clothing/Vendor/Set/Materials/Set Black.duf', { ty: 'preset_hierarchical_material', refs: [`${v}/Top/UV Sets/V/Base/default.dsf`, `${v}/Pants/UV Sets/V/Base/default.dsf`] }, {}, set),
    ]
    const [product] = buildLibrary(files).products
    const by = (name: string) => product.items.find((i) => i.name === name)!
    expect(by('Set Top').variants.map((x) => x.name)).toEqual(['Top Red'])
    expect(by('Set !All').variants.map((x) => x.name)).toEqual(['Set Black'])
    expect(by('Set Pants').variants).toHaveLength(0)
  })

  it('links a color that names no file to the piece whose geometry has its surfaces', () => {
    const pack = pkg('dress', 'dForce Sophisticated Collar Dress G9')
    const dir = 'People/Genesis 9/Clothing/OOT Sophisticated Collar Dress'
    const files = [
      file(`${dir}/Sophisticated Collar Dress.duf`, { ty: 'wearable', refs: ['data/oot/SoCoDr/Dress/Dress.dsf'] }, { dsf: { ty: 'Follower/Wardrobe/Dress', surfaces: ['cloth1', 'cloth2', 'collar'] } }, pack),
      file(`${dir}/Sophisticated Collar Belt.duf`, { ty: 'wearable', refs: ['data/oot/SoCoDr/Belt/Belt.dsf'] }, { dsf: { ty: 'Follower/Accessory/Belt', surfaces: ['belt', 'buckle'] } }, pack),
      file(`${dir}/Sophisticated Collar Dress !All.duf`, { ty: 'wearable', refs: ['data/oot/SoCoDr/Dress/Dress.dsf', 'data/oot/SoCoDr/Belt/Belt.dsf'] }, { dsf: { ty: 'Follower/Wardrobe/Dress', surfaces: ['cloth1', 'cloth2', 'collar', 'belt', 'buckle'] } }, pack),
      // the texture pack's presets: surfaces, no file
      file(`${dir}/MATS/Cloth 01 Colors/SoCoDr Cloth 1 Color Grey.duf`, { ty: 'preset_material', surfaces: ['cloth1'] }, {}, pack),
      file(`${dir}/MATS/Belt/SoCoDr Belt Brown.duf`, { ty: 'preset_material', surfaces: ['belt', 'buckle'] }, {}, pack),
      file(`${dir}/MATS/Styles/SoCoDr Style Night.duf`, { ty: 'preset_material', surfaces: ['cloth1', 'belt'] }, {}, pack),
      file(`${dir}/MATS/Odd/SoCoDr Lace.duf`, { ty: 'preset_material', surfaces: ['lace'] }, {}, pack),
    ]
    const index = buildLibrary(files)
    const [product] = index.products
    const by = (name: string) => product.items.find((i) => i.name === name)!
    // the dress, not the !All preset that has those surfaces too
    expect(by('Sophisticated Collar Dress').variants.map((v) => [v.name, v.link])).toEqual([['SoCoDr Cloth 1 Color Grey', 'surface']])
    expect(by('Sophisticated Collar Belt').variants.map((v) => v.name)).toEqual(['SoCoDr Belt Brown'])
    // a style over the dress's and the belt's surfaces goes on the one piece that has them all: the outfit preset
    expect(by('Sophisticated Collar Dress !All').variants.map((v) => v.name)).toEqual(['SoCoDr Style Night'])
    // a surface no piece has is left to the other links
    expect(index.byRel.get(`${dir}/MATS/Odd/SoCoDr Lace.duf`.toLowerCase())?.variant?.link).not.toBe('surface')
  })

  it('attaches a vehicle color to the vehicle', () => {
    const yacht = pkg('yacht', 'PW Ultimate Yacht Nexus')
    const files = [
      file('Props/Vehicles/PW Productions/PW Ultimate Yacht Nexus/PW UYN Bedroom ONLY.duf', { ty: 'scene_subset', refs: ['data/PW/Yacht/Bedroom/Bedroom.dsf'] }, { meta: { contentType: 'Prop' } }, yacht),
      file('Props/Vehicles/PW Productions/PW Ultimate Yacht Nexus/Materials/PW UYN Bed Linen Blue.duf', { ty: 'preset_material', refs: ['data/PW/Yacht/Bedroom/UV Sets/PW/Base/default.dsf'] }, {}, yacht),
    ]
    const [product] = buildLibrary(files).products
    expect(product.items.find((i) => i.kind === 'props')!.variants.map((x) => x.link)).toEqual(['folder'])
    expect(product.items.some((i) => i.kind === 'other')).toBe(false)
  })
})
