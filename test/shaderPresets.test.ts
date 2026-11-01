// A surface's Shader section: which of the library's shader presets it offers, under what heading, and what it says is on.

import { describe, expect, it } from 'vitest'
import { currentShader, isDrawnShader, isShaderItem, isShaderPreset, shaderGroups, shaderOptions, type ShaderFile } from '../src/lib/shaderPresets'

const file = (rel: string, extra: Partial<ShaderFile> = {}): ShaderFile => ({
  rel,
  name: rel.split('/').pop()!.replace(/\.duf$/, ''),
  thumb: `thumb:${rel}`,
  dufType: 'preset_shader',
  ...extra,
})

const GOLD = 'Shader Presets/Iray/DAZ Uber/Metal - Gold.duf'
const KG = 'Shader Presets/Nelmi/KaleidoGlow Fabric Iray Shaders/KaleidoGlow Fabricy Shaders/KaleidoGlow Fabric Shaders 01.duf'
const TILE = 'Shader Presets/Nelmi/KaleidoGlow Fabric Iray Shaders/KaleidoGlow Fabric Tiling Presets/KaleidoGlow Fabric Shaders Tile 01.duf'
const LACE = 'Shader Presets/Canary3d/Canarys Shaders - Needle Lace/CY3D Needle Lace 01 Lined.duf'

describe('shader presets', () => {
  it('finds them by type or folder, not a colour made for one item, a wearable or a scene', () => {
    expect(isShaderPreset(file(GOLD))).toBe(true)
    expect(isShaderPreset(file('Pack/My Shader.duf'))).toBe(true)
    expect(isShaderPreset(file('Pack/Other.duf', { dufType: undefined, meta: { contentType: 'Preset/Shader/Iray' } }))).toBe(true)
    expect(isShaderPreset(file(GOLD, { dufType: undefined, meta: { contentType: 'Preset/Shader/Iray', compatibilities: ['/AnySurface'] } }))).toBe(true)
    // FeSoul's hair colours, shader presets made for the hair
    expect(isShaderPreset(file('Materials/FeSoul/Red.duf', { dufType: undefined, meta: { contentType: 'Preset/Shader/MDL', compatibilities: ['/FE Hair'] } }))).toBe(false)
    expect(isShaderPreset(file('Shader Presets/FilaToon/Presets/Outline/FilaToon - Outline - Add.duf', { dufType: 'wearable' }))).toBe(false)
    expect(isShaderPreset(file('Shader Presets/omnifreaker/UberVolume/UberVolume Cone.duf', { dufType: 'scene' }))).toBe(false)
    expect(isShaderPreset(file('People/Genesis 9/Clothing/Top.duf', { dufType: 'wearable' }))).toBe(false)
  })

  it('leaves out what sets no values and the shaders the lowering cannot read', () => {
    for (const rel of [
      'Shader Presets/Iray/DAZ Uber/!Iray Uber Base.duf',
      'Shader Presets/Iray/DAZ Uber/4-Layer Uber PBR MDL.duf',
      'Shader Presets/Iray/Daz PBRSkin/Daz Iray PBRSkin.duf',
      'Shader Presets/Iray/Daz Volume/Simple OpenVDB MDL Volume.duf',
      'Shader Presets/Iray/OmniSurface/OmniHair Root-Tip Blend.duf',
      'Shader Presets/Iray/NVIDIA MDL Examples/Concrete.duf',
      'Shader Presets/DS Defaults/dzPlastic.duf',
      'Shader Presets/Shader Mixer/Chrome.duf',
      'Shader Presets/FilaToon/Presets/FilaToon - Skin.duf',
      'Shader Presets/omnifreaker/UberSurface/!UberSurface Base.duf',
      'Shader Presets/Age of Armour/Subsurface/!Subsurface Base Shader.duf',
    ])
      expect(isDrawnShader(file(rel)), rel).toBe(false)
    for (const rel of [GOLD, KG, TILE, LACE]) expect(isDrawnShader(file(rel)), rel).toBe(true)
  })

  it("groups them by folder under the vendor, DAZ's own first", () => {
    const groups = shaderGroups([file(TILE), file(KG), file(LACE), file('Shader Presets/Iray/DAZ Uber/Leather.duf'), file(GOLD), file('Shader Presets/DS Defaults/dzMatte.duf')])
    expect(groups.map((g) => g.product)).toEqual(['DAZ Uber', 'Canarys Shaders - Needle Lace', 'KaleidoGlow Fabric Iray Shaders · KaleidoGlow Fabric Tiling Presets', 'KaleidoGlow Fabric Iray Shaders · KaleidoGlow Fabricy Shaders'])
    expect(groups[0].tiles.map((t) => t.name)).toEqual(['Leather', 'Metal - Gold'])
    expect(groups[0].tiles[1]).toMatchObject({ rel: GOLD, thumb: `thumb:${GOLD}`, marked: true })
    expect(groups[0].tiles[1].haystack).toContain('gold')
  })

  it('says what is on: the surface as it came, a shader with the options over it, or an option alone', () => {
    const groups = shaderGroups([file(GOLD), file(KG), file(TILE)])
    expect(currentShader(null, groups)).toMatchObject({ own: true, rel: null, name: 'As it came' })
    expect(currentShader(undefined, groups).own).toBe(true)
    expect(currentShader({ rel: GOLD, options: [] }, groups)).toMatchObject({ own: false, rel: GOLD, name: 'Metal - Gold', product: 'DAZ Uber', thumb: `thumb:${GOLD}` })
    expect(currentShader({ rel: KG, options: [TILE] }, groups).product).toBe('KaleidoGlow Fabric Iray Shaders · KaleidoGlow Fabricy Shaders · KaleidoGlow Fabric Shaders Tile 01')
    expect(currentShader({ rel: null, options: [TILE] }, groups)).toMatchObject({ own: false, rel: TILE, name: 'KaleidoGlow Fabric Shaders Tile 01' })
    // gone from the library: its file's name still says it
    expect(currentShader({ rel: 'Shader Presets/Gone/Old Gold.duf', options: [] }, groups)).toMatchObject({ name: 'Old Gold', thumb: null, product: null })
  })

  it('knows a library item under Utilities for a shader, not another utility or a piece', () => {
    const files = (...rels: string[]) => rels.map((file) => ({ file, fits: [], renderer: '' as const }))
    expect(isShaderItem({ isUtility: true, files: files(GOLD) })).toBe(true)
    expect(isShaderItem({ isUtility: true, files: files('Scripts/Tool.duf') })).toBe(false)
    expect(isShaderItem({ isUtility: false, files: files(GOLD) })).toBe(false)
    expect(isShaderItem(undefined)).toBe(false)
  })

  it('presses the options as the grid compares them', () => {
    expect(shaderOptions({ rel: GOLD, options: [TILE] })).toEqual([TILE.toLowerCase()])
    expect(shaderOptions(null)).toEqual([])
  })
})
