// The Library sorts by the type DAZ records for a file, and folds a color preset under the piece
// it recolors. These are the content types a real library holds, plus the bow suit's links.

import { describe, expect, it } from 'vitest'
import { displayName, place, productFolder, type FileInfo } from '../src/lib/libraryKinds'

const file = (rel: string, meta?: FileInfo['meta'], dufType?: string): FileInfo => ({
  rel,
  name: rel.split('/').pop()!.replace(/\.duf$/i, ''),
  meta,
  dufType,
})

function kindOf(f: FileInfo) {
  return place([f])[0]
}

describe('type tabs', () => {
  const cases: [FileInfo, string, string?][] = [
    [file('People/Genesis 9/Characters/Mirel.duf', { contentType: 'Actor/Character' }), 'characters'],
    [file('People/Genesis 9/Clothing/Bow/All.duf', { contentType: 'Preset/Wearables' }), 'outfits'],
    [file('People/Genesis 9/Clothing/Bow/Shirt.duf', { contentType: 'Follower/Wardrobe/Shirt' }), 'tops'],
    [file('People/Genesis 9/Clothing/Bow/Coat.duf', { contentType: 'Follower/Wardrobe/Outerwear/Top' }), 'tops'],
    [file('People/Genesis 9/Clothing/Bow/Bra.duf', { contentType: 'Follower/Wardrobe/Underwear/Top' }), 'tops'],
    [file('People/Genesis 9/Clothing/Bow/Pants.duf', { contentType: 'Follower/Wardrobe/Pant' }), 'bottoms'],
    [file('People/Genesis 9/Clothing/Bow/Skirt.duf', { contentType: 'Follower/Wardrobe/Skirt' }), 'bottoms'],
    [file('People/Genesis 9/Clothing/Bow/Briefs.duf', { contentType: 'Follower/Wardrobe/Underwear/Bottom' }), 'bottoms'],
    [file('People/Genesis 9/Clothing/Bow/Dress.duf', { contentType: 'Follower/Wardrobe/Dress' }), 'fullbody'],
    [file('People/Genesis 9/Clothing/Bow/Suit.duf', { contentType: 'Follower/Wardrobe/Full-Body' }), 'fullbody'],
    [file('People/Genesis 9/Clothing/Bow/Shoes.duf', { contentType: 'Follower/Wardrobe/Footwear' }), 'shoes'],
    [file('People/Genesis 9/Clothing/Bow/Socks.duf', { contentType: 'Follower/Wardrobe/Socks' }), 'shoes'],
    [file('People/Genesis 9/Clothing/Bow/Hat.duf', { contentType: 'Follower/Wardrobe/Headwear' }), 'headwear'],
    [file('People/Genesis 9/Clothing/Bow/Gloves.duf', { contentType: 'Follower/Wardrobe/Gloves' }), 'accessories'],
    [file('People/Genesis 9/Accessories/Bow/Necklace.duf', { contentType: 'Follower/Accessory/Neck' }), 'accessories'],
    [file('People/Genesis 9/Props/Mug.duf', { contentType: 'Prop/Arm/Right/Hand' }), 'props', 'Hand-held'],
    [file('People/Genesis 9/Hair/Voss/Voss.duf', { contentType: 'Follower/Hair' }), 'hair'],
    [file('People/Genesis 9/Anatomy/Brows.duf', { contentType: 'Follower/Attachment/Head/Forehead/Eyebrows' }), 'body', 'Eyebrows'],
    [file('People/Genesis 9/Anatomy/Lashes.duf', { contentType: 'Follower/Attachment/Head/Face/Eyelashes' }), 'body', 'Eyelashes'],
    [file('People/Genesis 9/Characters/Skin.duf', { contentType: 'Preset/Materials/MDL', categories: ['/Default/Materials/Iray/Skin'] }), 'skin', 'Skin'],
    [file('People/Genesis 9/Characters/Eyes.duf', { contentType: 'Preset/Materials/MDL', categories: ['/Default/Materials/Iray/Eyes/Eye Colors'] }), 'skin', 'Eyes'],
    [file('People/Genesis 9/Characters/Tattoo.duf', { contentType: 'Preset/Layered-Image', categories: ['/Default/Materials/Iray/Skin/Tattoos'] }), 'skin', 'Tattoos'],
    [file('People/Genesis 9/Shapes/Body.duf', { contentType: 'Preset/Morph/Apply' }), 'shapes'],
    [file('People/Genesis 9/Poses/Stand.duf', { contentType: 'Preset/Pose', categories: ['/Default/Poses/By Region/Full Body'] }), 'poses', 'Full body'],
    [file('People/Genesis 9/Poses/Hands.duf', { contentType: 'Preset/Pose/Hand', categories: ['/Default/Poses/By Region/Partial Body/Hands'] }), 'poses', 'Hands'],
    [file('People/Genesis 9/Expressions/Smile.duf', { contentType: 'Preset/Pose', categories: ['/Default/Poses/Expressions/Full Face'] }), 'poses', 'Expressions'],
    [file('Props/Office/Chair.duf', { contentType: 'Prop' }), 'props'],
    [file('Props/Office/Room.duf', { contentType: 'Set' }), 'props', 'Sets'],
    [file('Light Presets/Key.duf', { contentType: 'Preset/Light' }), 'scene', 'Lights'],
    [file('Camera Presets/Close.duf', { contentType: 'Preset/Camera' }), 'scene', 'Cameras'],
    [file('Render Settings/Day.duf', { contentType: 'Preset/Render-Settings' }), 'scene', 'Render'],
    [file('Scenes/Studio.duf', { contentType: 'Scene' }), 'scene', 'Scenes'],
  ]

  it.each(cases)('sorts %# by its content type', (f, kind, sub) => {
    const p = kindOf(f)
    expect(p.kind).toBe(kind)
    expect(p.isUtility).toBe(false)
    if (sub) expect(p.sub).toBe(sub)
  })

  it("lists a shader preset made for one item as that item's colour", () => {
    const hair = 'People/Genesis 9/Hair/FeSoul/dForce Strand-Based FE Shawl Long Hair'
    const p = kindOf(
      file(`${hair}/MATs/FE SH Material 01 Yellowish Orange.duf`, {
        contentType: 'Preset/Shader/MDL',
        categories: ['/Default/Shaders/Iray/Hair'],
        compatibilities: ['/dForce Strand-Based FE Shawl Long Hair for Genesis 9/dForce Strand-Based FE Shawl Long Hair'],
      }),
    )
    expect([p.kind, p.sub, p.isUtility]).toEqual(['hair', 'Colors', false])
  })

  it('hides scripts, shaders, reset poses and info files until asked', () => {
    expect(kindOf(file('Scripts/Fix.duf', { contentType: 'Script/Utility' })).isUtility).toBe(true)
    expect(kindOf(file('Shader Presets/Color.duf', { contentType: 'Preset/Shader/MDL' })).kind).toBe('utilities')
    expect(kindOf(file('Shader Presets/Iray/DAZ Uber/!Iray Uber Base.duf', { contentType: 'Preset/Shader/MDL', categories: ['/Default/Shaders/Iray/Uber'], compatibilities: ['/AnySurface'] })).kind).toBe('utilities')
    expect(kindOf(file('People/Genesis 9/Shapes/Remove.duf', { contentType: 'Preset/Morph/Remove' })).isUtility).toBe(true)
    expect(kindOf(file('People/Genesis 9/Hair/Voss/Materials/Settings.duf', { contentType: 'Preset/Materials/MDL', categories: ['/Default/Materials/Iray/Hair/Settings'] })).isUtility).toBe(true)
    const reset = kindOf(file('People/Genesis 9/Poses/Reset.duf', { contentType: 'Preset/Pose', categories: ['/Default/Poses/Other/Reset'] }))
    expect(reset.isUtility).toBe(true)
    expect(kindOf(file('People/Genesis 8 Female/Clothing/Pretty3D/Set/Materials/BLS Set !Info.duf')).isUtility).toBe(true)
  })

  it('sorts the pieces a real library was putting in the wrong tab', () => {
    const hair = file('People/Genesis 8 Female/Hair/FeSoul/FE Messy High Ponytail Hair/!!FE Messy High Ponytail Hair.duf', undefined, 'wearable')
    expect(kindOf(hair).isUtility).toBe(false)
    expect(kindOf(hair).kind).toBe('hair')
    expect(displayName(hair.name)).toBe('FE Messy High Ponytail Hair')
    const earrings = file('People/Genesis 9/Hair/FeSoul/FE Messy High Ponytail Hair/FE Messy High Ponytail Hair Left Earrings 01.duf', undefined, 'wearable')
    expect(kindOf(earrings).kind).toBe('accessories')
    expect(kindOf(file('People/Genesis 9/Accessories/esha/Exquisite Jewelry/ExJ ! Full Set.duf', undefined, 'wearable')).isUtility).toBe(false)
    expect(kindOf(file('Animals/Millennium SubDragon/SubDragon LE.duf', { contentType: 'Actor' })).kind).toBe('props')
    expect(kindOf(file('People/Genesis 9/Characters/Mirel.duf', { contentType: 'Actor' })).kind).toBe('characters')
    expect(kindOf(file('Vehicles/PinkSlip/Mercury LXV/Mercury LXV.duf', { contentType: 'Actor' })).kind).toBe('props')
    const phone = file('People/Genesis 9/3d sugar/text & chill/T&C 0 Wearable Left Hand.duf', {
      contentType: 'Preset/Wearables',
      categories: ['/Default/Props/Electrical'],
    })
    expect(kindOf(phone)).toMatchObject({ kind: 'props', sub: 'Hand-held' })
    expect(kindOf(file('People/Genesis 9/Characters/morghana/MOR Astiza/MOR Astiza Eyebrows.duf', undefined, 'wearable'))).toMatchObject({
      kind: 'body',
      sub: 'Eyebrows',
    })
    expect(kindOf(file('People/Genesis 9/Characters/morghana/MOR Astiza/MOR Astiza.duf', undefined, 'character')).kind).toBe('characters')
    // whole tokens: "Cobra" is not a bra, "What" is not a hat, "Chair" is not hair
    expect(kindOf(file('People/Genesis 9/Clothing/Vendor/Cobra.duf', undefined, 'wearable')).kind).toBe('outfits')
    expect(kindOf(file('People/Genesis 9/Clothing/Vendor/What.duf', undefined, 'wearable')).kind).toBe('outfits')
    expect(kindOf(file('People/Genesis 9/Clothing/Vendor/Chair.duf', undefined, 'wearable')).kind).not.toBe('hair')
    expect(kindOf(file('People/Genesis 9/Clothing/Vendor/Cobra Bra.duf', undefined, 'wearable')).kind).toBe('tops')
    expect(kindOf(file('People/Genesis 9/Accessories/Vendor/Hat Pin.duf', undefined, 'wearable')).kind).toBe('accessories')
  })

  it('reads categories and the types the file declares', () => {
    expect(kindOf(file('People/Genesis 9/Accessories/Ring.duf', { contentType: 'Follower/Wardrobe/Jewelry' })).kind).toBe('accessories')
    expect(kindOf(file('People/Genesis 8 Female/Clothing/Moyu/Boots/Left.duf', { contentType: 'Prop/Leg/Left/Foot' })).kind).toBe('accessories')
    expect(kindOf(file('People/Genesis 9/Characters/Ear.duf', { contentType: 'Prop/Head/Ear/Left' })).kind).toBe('accessories')
    expect(kindOf(file('People/Genesis 9/Shapes/Smooth.duf', { contentType: 'Modifier/Shape' })).kind).toBe('shapes')
    expect(kindOf(file('People/Genesis 9/Shapes/Smooth.duf', { contentType: 'Modifier/Smoothing' })).isUtility).toBe(true)
    expect(kindOf(file('Scenes/Room.duf', { contentType: 'Scene/Subset' })).kind).toBe('scene')
    expect(kindOf(file('People/Genesis 9/Clothing/Bow/Subset.duf', { contentType: 'Scene/Subset' })).kind).toBe('outfits')
    expect(kindOf(file('Camera Presets/Close.duf', undefined, 'preset_camera'))).toMatchObject({ kind: 'scene', sub: 'Cameras' })
    expect(kindOf(file('People/Genesis 9/Shapes/Bulge.duf', undefined, 'preset_dform')).isUtility).toBe(true)
    expect(kindOf(file('Scene Builder/Starter Essentials/Barefoot Dancer Outfit.duf', { contentType: 'Preset/Wearables', categories: ['/Default/Scene Builder/Wardrobe'] })).kind).toBe('scene')
    expect(kindOf(file('People/Genesis 9/Clothing/Bow/Shoes.duf', { contentType: 'Preset/Wearables', categories: ['/Default/Wardrobe/Footwear'] })).kind).toBe('shoes')
  })

  it('falls back to the type the file declares, then to its folders', () => {
    expect(kindOf(file('People/Genesis 9/Clothing/Coat.duf', undefined, 'wearable')).kind).toBe('tops')
    expect(kindOf(file('People/Genesis 9/Poses/Sit.duf', undefined, 'preset_pose')).kind).toBe('poses')
    expect(kindOf(file('People/Genesis 9/Hair/Bob.duf', undefined, 'wearable')).kind).toBe('hair')
    expect(kindOf(file('Props/Chair.duf', undefined, 'prop')).kind).toBe('props')
    expect(kindOf(file('People/Genesis 9/Characters/Mirel.duf')).kind).toBe('characters')
  })
})

describe('color presets', () => {
  const bow = [
    file('People/Genesis 9/Clothing/Sjdlkad/dForce Casual Bow Suit Outfit/CBSO All Outfit.duf', {
      contentType: 'Preset/Wearables',
      product: 'dForce Casual Bow Suit Outfit for Genesis 9',
      compatibilityBase: '/dForce Casual Bow Suit Outfit for Genesis 9',
      compatibilities: ['/Genesis 9/Base'],
    }),
    file('People/Genesis 9/Clothing/Sjdlkad/dForce Casual Bow Suit Outfit/CBSO Coat.duf', {
      contentType: 'Follower/Wardrobe/Outerwear/Top',
      product: 'dForce Casual Bow Suit Outfit for Genesis 9',
      compatibilityBase: '/dForce Casual Bow Suit Outfit for Genesis 9/CBSO Coat',
      compatibilities: ['/Genesis 9/Base'],
    }),
    file('People/Genesis 9/Clothing/Sjdlkad/dForce Casual Bow Suit Outfit/CBSO Pants.duf', {
      contentType: 'Follower/Wardrobe/Pant',
      product: 'dForce Casual Bow Suit Outfit for Genesis 9',
      compatibilityBase: '/dForce Casual Bow Suit Outfit for Genesis 9/CBSO Pants',
    }),
    file('People/Genesis 9/Clothing/Sjdlkad/dForce Casual Bow Suit Outfit/CBSO Shoes.duf', {
      contentType: 'Follower/Wardrobe/Footwear',
      product: 'dForce Casual Bow Suit Outfit for Genesis 9',
      compatibilityBase: '/dForce Casual Bow Suit Outfit for Genesis 9/CBSO Shoes',
    }),
    file('People/Genesis 9/Clothing/Sjdlkad/dForce Casual Bow Suit Outfit/Materials/Coat/CBSO Coat Black.duf', {
      contentType: 'Preset/Materials/MDL',
      categories: ['/Default/Materials/Iray/Wardrobe'],
      compatibilities: ['/dForce Casual Bow Suit Outfit for Genesis 9/CBSO Coat'],
    }),
    file('People/Genesis 9/Clothing/Sjdlkad/dForce Casual Bow Suit Outfit/Materials/Coat/CBSO Coat Blue.duf', {
      contentType: 'Preset/Materials/MDL',
      compatibilities: ['/dForce Casual Bow Suit Outfit for Genesis 9/CBSO Coat'],
    }),
    file('People/Genesis 9/Clothing/Sjdlkad/dForce Casual Bow Suit Outfit/Materials/All/CBSO All Black.duf', {
      contentType: 'Preset/Materials/MDL',
      compatibilities: ['/dForce Casual Bow Suit Outfit for Genesis 9'],
    }),
  ]

  it('puts each bow suit color on the piece it names', () => {
    const placed = place(bow)
    expect(placed.map((p) => p.kind)).toEqual(['outfits', 'tops', 'bottoms', 'shoes', 'tops', 'tops', 'outfits'])
    expect(placed[4].parent).toBe(1)
    expect(placed[5].parent).toBe(1)
    // a color of the whole product lands on the outfit
    expect(placed[6].parent).toBe(0)
    expect(placed[1].parent).toBeUndefined()
  })

  it('does not fold a pose or a skin preset into a character', () => {
    const files = [
      file('People/Genesis 9/Characters/Base.duf', {
        contentType: 'Actor/Character',
        product: 'Genesis 9',
        compatibilityBase: '/Genesis 9/Base',
      }),
      file('People/Genesis 9/Poses/Stand.duf', { contentType: 'Preset/Pose', compatibilities: ['/Genesis 9/Base'] }),
      file('People/Genesis 9/Characters/Skin/Tan.duf', {
        contentType: 'Preset/Materials/MDL',
        categories: ['/Default/Materials/Iray/Skin'],
        compatibilities: ['/Genesis 9/Base'],
      }),
    ]
    const placed = place(files)
    expect(placed[1].parent).toBeUndefined()
    expect(placed[2].kind).toBe('skin')
    expect(placed[2].parent).toBeUndefined()
  })

  it('without metadata, uses the product folder and the longest name prefix', () => {
    const files = [
      file('People/Genesis 9/Clothing/Sjdlkad/Bow/CBSO Coat.duf', undefined, 'wearable'),
      file('People/Genesis 9/Clothing/Sjdlkad/Bow/CBSO Pants.duf', undefined, 'wearable'),
      file('People/Genesis 9/Clothing/Sjdlkad/Bow/Materials/Coat/CBSO Coat Black.duf', undefined, 'preset_material'),
      file('People/Genesis 9/Hair/Voss/Voss Hair.duf', undefined, 'wearable'),
      file('People/Genesis 9/Hair/Voss/Materials/Voss Hair Blonde.duf', undefined, 'preset_material'),
    ]
    expect(productFolder(files[0].rel)).toBe(productFolder(files[2].rel))
    expect(productFolder('People/Genesis 8/Clothing/priap/dForce GHoth Outfit G8/Iray Materials/GHoth/GHoth Skirt G8.duf')).toBe(
      'people/genesis 8/clothing/priap/dforce ghoth outfit g8',
    )
    expect(productFolder('Materials/fesoul/fe messy high ponytail hair/dye colors/Red.duf')).toBe('materials/fesoul/fe messy high ponytail hair')
    expect(productFolder('People/Genesis 9/Hair/FeSoul/FE Messy High Ponytail Hair/Earrings Colors/Gem.duf')).toBe(
      'people/genesis 9/hair/fesoul/fe messy high ponytail hair',
    )
    const placed = place(files)
    expect(placed[2].parent).toBe(0)
    expect(placed[4].parent).toBe(3)
    expect(placed[4].kind).toBe('hair')
  })

  it('leaves a color that matches nothing as its own card', () => {
    const placed = place([file('People/Genesis 9/Clothing/Loose/Materials/Red.duf', { contentType: 'Preset/Materials/MDL', categories: ['/Default/Materials/Iray/Wardrobe'] })])
    expect(placed[0].parent).toBeUndefined()
    expect(placed[0].kind).toBe('outfits')
  })
})
