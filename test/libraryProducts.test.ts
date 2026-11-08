import { describe, expect, it } from 'vitest'
import type { AssetPackage } from '../src/lib/ipc'
import { buildLibrary, pickFile, sortProducts, type LibraryFile } from '../src/lib/libraryProducts'

const pkg = (id: string, name: string): AssetPackage => ({ id, name, sku: null, source: '', installedAt: '', fileCount: 1, image: null, bytes: 0, items: [] })

function file(rel: string, meta?: LibraryFile['meta'], dufType?: string, pack?: AssetPackage): LibraryFile {
  return { rel, name: rel.split('/').pop()!.replace(/\.duf$/i, ''), meta, dufType, source: 'installed', thumb: null, pkg: pack ?? null }
}

describe('products', () => {
  it('merges the Moyu G8 and G9 boots into one piece with 16 colors', () => {
    const pack = pkg('moyu', 'Moyu Vogue Tall Boots')
    const product = 'Moyu Vogue Tall Boots for Genesis 9, 8, and 8.1 Female'
    const boots = (gen: 'G8' | 'G9', figure: string) =>
      file(`People/${figure}/Clothing/Moyu/Moyu Vogue Tall Boots/Moyu Vogue Tall Boots ${gen}.duf`, {
        contentType: 'Follower/Wardrobe/Footwear',
        product,
        compatibilityBase: `/${product}/Moyu Vogue Tall Boots ${gen}`,
        compatibilities: [gen === 'G9' ? '/Genesis 9/Base' : '/Genesis 8/Female'],
      }, undefined, pack)
    const color = (gen: 'G8' | 'G9', figure: string, n: number) =>
      file(`People/${figure}/Clothing/Moyu/Moyu Vogue Tall Boots/Materials/${n} Moyu Vogue Tall Boots ${gen} Mat.duf`, {
        contentType: 'Preset/Materials/MDL',
        categories: ['/Default/Materials/Iray/Wardrobe'],
        compatibilities: [`/${product}/Moyu Vogue Tall Boots ${gen}`],
      }, undefined, pack)
    const files = [boots('G8', 'Genesis 8 Female'), boots('G9', 'Genesis 9')]
    for (let n = 1; n <= 16; n++) {
      files.push(color('G8', 'Genesis 8 Female', n), color('G9', 'Genesis 9', n))
    }
    const index = buildLibrary(files)
    expect(index.products).toHaveLength(1)
    const piece = index.products[0].items.find((i) => i.role === 'piece')!
    expect(piece.files.map((f) => f.fits[0]?.gen).sort()).toEqual(['g8', 'g9'])
    expect(piece.variants).toHaveLength(16)
    expect(piece.variants[0].files).toHaveLength(2)
    expect(index.products[0].colors).toHaveLength(0)
    expect(pickFile(piece.files, { gen: 'g9' })?.file).toContain('Genesis 9')
  })

  it("lists a car's script material presets (.dsa) as its colours, named without the extension", () => {
    const pack = pkg('amg', 'Mercedes-Benz AMG GT Coupe 2026')
    const dir = 'Props/SamGrey/Mercedes-Benz AMG GT Coupe 2026'
    const dsa = (rel: string, surfaces: string[]): LibraryFile => ({ ...file(rel, undefined, undefined, pack), name: rel.split('/').pop()!.slice(0, -4), duf: { ty: 'preset_material', surfaces } })
    const files = [
      file(`${dir}/Mercedes-Benz AMG GT Coupe 2026.duf`, undefined, 'prop', pack),
      dsa(`${dir}/Lights/Mercedes-Benz AMG GT Coupe 2026_LIGHTS GAUGES ON.dsa`, ['gauges']),
      dsa(`${dir}/Lights/Neon Lights/Mercedes-Benz AMG GT Coupe 2026_NEON LIGHT BLUE.dsa`, ['neon']),
      dsa(`${dir}/Materials/Mercedes-Benz AMG GT Coupe 2026_Red.dsa`, ['paint']),
    ]
    const [product] = buildLibrary(files).products
    // the car's own: its one piece's variants
    expect(product.items.map((i) => i.name)).toEqual(['Mercedes-Benz AMG GT Coupe 2026'])
    expect(product.items[0].variants.map((v) => v.name).sort()).toEqual([
      'Mercedes-Benz AMG GT Coupe 2026_LIGHTS GAUGES ON',
      'Mercedes-Benz AMG GT Coupe 2026_NEON LIGHT BLUE',
      'Mercedes-Benz AMG GT Coupe 2026_Red',
    ])
  })

  it('puts a bikini set color on the product, not on either piece', () => {
    const pack = pkg('bikini', 'Pornstar Bikini Set')
    const files = [
      file('People/Genesis 9/Clothing/booperfooper/Pornstar Bikini Set/Pornstar Bra.duf', undefined, 'wearable', pack),
      file('People/Genesis 9/Clothing/booperfooper/Pornstar Bikini Set/Pornstar Panty.duf', undefined, 'wearable', pack),
      file('People/Genesis 9/Clothing/booperfooper/Pornstar Bikini Set/Materials/Blacked.duf', undefined, 'preset_material', pack),
      file('People/Genesis 9/Clothing/booperfooper/Pornstar Bikini Set/Materials/Brazzers.duf', undefined, 'preset_material', pack),
    ]
    const [product] = buildLibrary(files).products
    expect(product.colors.map((c) => c.name).sort()).toEqual(['Blacked', 'Brazzers'])
    expect(product.items.every((i) => i.variants.length === 0)).toBe(true)
  })

  it('attaches a texture add-on to the piece it recolors', () => {
    const base = pkg('base', 'dForce Front Cut Bodysuit')
    const addon = pkg('versus', 'VERSUS - dForce Front Cut Bodysuit Texture Add-On')
    const baseName = '/dForce Front Cut Bodysuit for Genesis 9/LF FrontCut Bodysuit'
    const files = [
      file('People/Genesis 9/Clothing/LilFlame/Front Cut Bodysuit/LF FrontCut Bodysuit.duf', {
        contentType: 'Follower/Wardrobe/Full-Body',
        product: 'dForce Front Cut Bodysuit for Genesis 9',
        compatibilityBase: baseName,
      }, undefined, base),
      file('People/Genesis 9/Clothing/LilFlame/Front Cut Bodysuit/Materials/VERSUS/FC Bodysuit 01 Summer Tease.duf', {
        contentType: 'Preset/Materials/MDL',
        categories: ['/Default/Materials/Iray/Wardrobe'],
        product: 'VERSUS - dForce Front Cut Bodysuit Texture Add-On',
        compatibilities: [baseName],
      }, undefined, addon),
    ]
    const index = buildLibrary(files)
    const suit = index.products.find((p) => p.key === 'pkg:base')!
    const extra = index.products.find((p) => p.key === 'pkg:versus')!
    expect(suit.items[0].variants.map((v) => v.name)).toEqual(['FC Bodysuit 01 Summer Tease'])
    expect(suit.items[0].variants[0].addOn).toBe(true)
    expect(extra.addOnOf).toBe('pkg:base')
  })

  it('keeps the ponytail hair and its earrings, each with its own colors', () => {
    const pack = pkg('fe', 'dForce FE Messy High Ponytail')
    const files = [
      file('People/Genesis 9/Hair/FeSoul/FE Messy High Ponytail Hair/!!FE Messy High Ponytail Hair.duf', undefined, 'wearable', pack),
      file('People/Genesis 9/Hair/FeSoul/FE Messy High Ponytail Hair/FE Messy High Ponytail Hair Left Earrings 01.duf', undefined, 'wearable', pack),
      file('People/Genesis 9/Hair/FeSoul/FE Messy High Ponytail Hair/Materials/FE MH Black.duf', undefined, 'preset_material', pack),
      file('People/Genesis 9/Hair/FeSoul/FE Messy High Ponytail Hair/Earrings Colors/FE MH Earrings Gem 01 Dark Blue.duf', undefined, 'preset_material', pack),
    ]
    const [product] = buildLibrary(files).products
    const hair = product.items.find((i) => i.kind === 'hair')!
    const earrings = product.items.find((i) => i.kind === 'accessories')!
    expect(hair.name).toBe('FE Messy High Ponytail Hair')
    expect(hair.variants.map((v) => v.name)).toEqual(['FE MH Black'])
    expect(earrings.variants.map((v) => v.name)).toEqual(['FE MH Earrings Gem 01 Dark Blue'])
    expect(product.kinds).toEqual(expect.arrayContaining(['hair', 'accessories']))
  })

  it('merges an Iray copy and a 3Delight copy', () => {
    const pack = pkg('andromeda', 'Andromeda')
    const files = [
      file('People/Genesis 8 Female/Clothing/Andromeda/Iray/Andromeda Dress.duf', undefined, 'wearable', pack),
      file('People/Genesis 8 Female/Clothing/Andromeda/3Delight/Andromeda Dress.duf', undefined, 'wearable', pack),
    ]
    const [product] = buildLibrary(files).products
    expect(product.items).toHaveLength(1)
    expect(product.items[0].files.map((f) => f.renderer)).toEqual(['iray', '3delight'])
  })

  it('lists a file installed by two packages once', () => {
    const rel = 'People/Genesis 9/Clothing/Shared/Coat.duf'
    const files = [file(rel, undefined, 'wearable', pkg('a', 'A')), file(rel, undefined, 'wearable', pkg('b', 'B'))]
    const index = buildLibrary(files)
    expect(index.products).toHaveLength(1)
    expect(index.products[0].key).toBe('pkg:a')
    expect(index.byRel.get(rel.toLowerCase())?.product.key).toBe('pkg:a')
  })

  it('names a dtt package from its folder', () => {
    const pack = pkg('dtt', 'dtt_ThighHighBalletBoots_p2_333282')
    const [product] = buildLibrary([
      file('People/Genesis 8 Female/Clothing/Vendor/Thigh High Ballet Boots/Boots.duf', undefined, 'wearable', pack),
    ]).products
    expect(product.name).toBe('Thigh High Ballet Boots')
  })
})

describe('Skyrim mods and the order', () => {
  it("puts an installed Skyrim mod's meshes on the clothing tabs by their names", () => {
    const pack = pkg('skyrim-1', 'LDD - Gothic Helga Retexture CBBE 4K')
    const nif = (rel: string, name: string): LibraryFile => ({ rel: `Skyrim/LDD - Gothic Helga Retexture CBBE 4K/meshes/Fuse00/Armor/${rel}`, name, source: 'installed', thumb: null, pkg: pack })
    const [product] = buildLibrary([nif('Helga/Helga_dress_1.nif', 'Helga dress'), nif('Helga/Helga_boots_1.nif', 'Helga boots'), nif('Helga/Helga_choker_1.nif', 'Helga choker'), nif('Jackets/Helga_cape_1.nif', 'Helga cape')]).products
    const tabs = Object.fromEntries(product.items.map((i) => [i.name, [i.kind, i.role]]))
    expect(tabs).toEqual({
      'Helga dress': ['fullbody', 'piece'],
      'Helga boots': ['shoes', 'piece'],
      'Helga choker': ['accessories', 'piece'],
      // nothing in its name says, so its folder does
      'Helga cape': ['tops', 'piece'],
    })
    expect(product.name).toBe('LDD - Gothic Helga Retexture CBBE 4K')
    expect(product.vendor).toBe('Skyrim')
  })

  it('orders products by when they came to the library, the undated last', () => {
    const at = (id: string, installedAt: string) => ({ ...pkg(id, id), installedAt })
    const daz = (rel: string, added?: number): LibraryFile => ({ rel, name: rel.split('/').pop()!.replace(/\.duf$/, ''), source: 'daz', thumb: null, pkg: null, dufType: 'wearable', added })
    const products = buildLibrary([
      file('People/Genesis 9/Clothing/A/Alpha.duf', undefined, 'wearable', at('alpha', '2026-11-01T10:00:00Z')),
      file('People/Genesis 9/Clothing/B/Beta.duf', undefined, 'wearable', at('beta', '2026-11-08T10:00:00Z')),
      daz('People/Genesis 9/Clothing/C/Gamma/Gamma.duf', Date.parse('2026-11-05T10:00:00Z')),
      daz('People/Genesis 9/Clothing/D/Delta/Delta.duf'),
    ]).products
    const names = (sort: 'name' | 'newest' | 'oldest') => sortProducts(products, sort).map((p) => p.name)
    expect(names('name')).toEqual(['alpha', 'beta', 'Delta', 'Gamma'])
    expect(names('newest')).toEqual(['beta', 'Gamma', 'alpha', 'Delta'])
    expect(names('oldest')).toEqual(['alpha', 'Gamma', 'beta', 'Delta'])
  })
})
