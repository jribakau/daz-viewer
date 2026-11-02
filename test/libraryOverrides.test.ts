// What the user changes about where an item goes is applied over what the library decides, and
// undoing a change leaves nothing behind in the overrides file.

import { describe, expect, it } from 'vitest'
import type { AssetPackage } from '../src/lib/ipc'
import { buildLibrary, type LibraryFile } from '../src/lib/libraryProducts'
import { emptyOverrides, fileOverride, hiddenFiles, newerOverrides, parseOverrides, withFiles, withProduct } from '../src/lib/libraryOverrides'

const pack: AssetPackage = { id: 'set', name: 'Set', sku: null, source: '', installedAt: '', fileCount: 1, image: null, bytes: 0, items: [] }
const file = (rel: string, ty: string, refs: string[] = []): LibraryFile => ({
  rel,
  name: rel.split('/').pop()!.replace(/\.duf$/i, ''),
  dufType: ty,
  duf: { ty, refs },
  source: 'installed',
  thumb: null,
  pkg: pack,
})

const dir = 'People/Genesis 9/Clothing/Vendor/Set'
const files = [
  file(`${dir}/Set Top.duf`, 'wearable', ['data/V/Set/Top/Top.dsf']),
  file(`${dir}/Set Pants.duf`, 'wearable', ['data/V/Set/Pants/Pants.dsf']),
  file(`${dir}/Materials/Top Red.duf`, 'preset_material', ['data/V/Set/Top/UV Sets/V/Base/default.dsf']),
  file(`${dir}/Odd Thing.duf`, 'wearable', ['data/V/Set/Odd/Odd.dsf']),
]
const item = (index: ReturnType<typeof buildLibrary>, name: string) => index.products[0].items.find((i) => i.name === name)

describe('overrides', () => {
  it('moves an item to another tab and chip, and puts it back', () => {
    let o = withFiles(emptyOverrides(), [`${dir}/Odd Thing.duf`], { tab: 'accessories', sub: '' }, 1)
    const moved = item(buildLibrary(files, o), 'Odd Thing')!
    expect([moved.kind, moved.source]).toEqual(['accessories', 'user'])
    o = withFiles(o, [`${dir}/Odd Thing.duf`], { tab: undefined, sub: undefined }, 2)
    expect(o.files).toEqual({})
    expect(item(buildLibrary(files, o), 'Odd Thing')!.source).not.toBe('user')
  })

  it('attaches a color to another piece or to the whole set', () => {
    const before = buildLibrary(files)
    expect(item(before, 'Set Top')!.variants.map((v) => v.link)).toEqual(['folder'])
    const onPants = buildLibrary(files, withFiles(emptyOverrides(), [`${dir}/Materials/Top Red.duf`], { attachTo: `${dir}/Set Pants.duf` }, 1))
    expect(item(onPants, 'Set Pants')!.variants.map((v) => [v.name, v.link])).toEqual([['Top Red', 'user']])
    expect(item(onPants, 'Set Top')!.variants).toHaveLength(0)
    const onSet = buildLibrary(files, withFiles(emptyOverrides(), [`${dir}/Materials/Top Red.duf`], { attachTo: '' }, 1))
    expect(onSet.products[0].colors.map((v) => v.name)).toEqual(['Top Red'])
  })

  it('hides a file and remembers which product to offer it back on', () => {
    const o = withFiles(emptyOverrides(), [`${dir}/Odd Thing.duf`], { hidden: true, product: 'pkg:set' }, 1)
    expect(item(buildLibrary(files, o), 'Odd Thing')).toBeUndefined()
    expect(hiddenFiles(o, 'pkg:set')).toEqual([`${dir}/Odd Thing.duf`.toLowerCase()])
    // shown again: the product it came from is not reason enough to keep the entry
    expect(withFiles(o, hiddenFiles(o, 'pkg:set'), { hidden: undefined }, 2).files).toEqual({})
    expect(fileOverride(o, `${dir.toUpperCase()}/ODD THING.duf`)?.hidden).toBe(true)
  })

  it('keeps products as favourites and reads back only its own shape', () => {
    const o = withProduct(emptyOverrides(), 'pkg:Set', { favorite: true }, 1)
    expect(o.products).toEqual({ 'pkg:set': { favorite: true, at: 1 } })
    expect(withProduct(o, 'pkg:set', { favorite: undefined }, 2).products).toEqual({})
    expect(parseOverrides(JSON.parse(JSON.stringify(o)))).toEqual(o)
    expect(parseOverrides({ version: 9 })).toEqual(emptyOverrides())
    // which the app must not save over: it isn't this app's
    expect(newerOverrides({ version: 9 })).toBe(true)
    // this app's, or nothing it knows: shown as none and saved over, as no newer app wrote it
    expect(newerOverrides(JSON.parse(JSON.stringify(o)))).toBe(false)
    expect(newerOverrides({})).toBe(false)
    expect(newerOverrides(null)).toBe(false)
    expect(parseOverrides(null)).toEqual(emptyOverrides())
  })
})
