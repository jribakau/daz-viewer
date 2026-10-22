// The glTF material each kind of DAZ surface exports as, for our renderer and for other tools,
// and what a live edit of it sends. Texture slots are shown by what they ask for.

import { describe, expect, it } from 'vitest'
import { parseDsonSurface } from '../../src/lib/materials/parse/dson'
import { forGlb, forLive, toGltf, volumeMedium, singleScatterAlbedo, type GltfMaterial, type TextureSlot } from '../../src/lib/rtx/gltf'
import { channels, stubTextures } from '../materials/describe'
import { CASES } from '../materials/surfaces'

/** Slots as readable text, textures by name. */
function readable(value: unknown): unknown {
  if (Array.isArray(value)) return value.map(readable)
  // the last digit of a float depends on the platform's math library
  if (typeof value === 'number') return Number(value.toPrecision(10))
  if (!value || typeof value !== 'object') return value
  const o = value as Record<string, unknown>
  if ('slot' in o) {
    const slot = o.slot as TextureSlot
    const name = (t: { name: string } | null) => t?.name ?? '-'
    const desc =
      slot.op === 'metal-rough'
        ? `metal-rough(${name(slot.roughness)}, ${name(slot.metalness)})`
        : slot.op === 'normal-bump'
          ? `normal-bump(${slot.normal.name}, ${slot.bump.name} @${slot.bumpStrength})`
          : slot.op === 'base'
          ? `base(${name(slot.color)} x #${slot.factor.getHexString()}, alpha ${name(slot.alpha)}, makeup ${slot.makeup ? `${name(slot.makeup.map)}/${name(slot.makeup.weightMap)}` : '-'})`
          : `${slot.op}(${slot.texture.name})`
    return { ...o, slot: desc }
  }
  const out: Record<string, unknown> = {}
  for (const [k, v] of Object.entries(o)) out[k] = typeof v === 'number' ? +v.toFixed(4) : readable(v)
  return out
}

describe('glTF materials', () => {
  const tex = stubTextures()
  for (const c of CASES) {
    const s = parseDsonSurface(c.name, c.ch, tex)
    it(`${c.name} for the RTX renderer`, () => {
      expect(readable(forGlb(toGltf(s, { target: 'rtx', emission: 2.5 })))).toMatchSnapshot()
    })
    it(`${c.name} for a file`, () => {
      expect(readable(forGlb(toGltf(s, { target: 'file' })))).toMatchSnapshot()
    })
  }
  it('live edit keeps factors and drops textures', () => {
    const s = parseDsonSurface('Face PBR', CASES.find((c) => c.name === 'Face PBR')!.ch, tex)
    const live = forLive(toGltf(s, { target: 'rtx' }))
    expect(JSON.stringify(live)).not.toContain('slot')
    expect(readable(live)).toMatchSnapshot()
  })
  it('inspector edits lay over the derived material', () => {
    const s = parseDsonSurface('Face', CASES.find((c) => c.name === 'Face')!.ch, tex)
    const plain = toGltf(s, { target: 'rtx' })
    s.edits = { roughness: 0.2, metalness: 0.5, specular: 0.3, clearcoat: 0.8, clearcoatRoughness: 0.4, normalStrength: 2, doubleSided: true, alphaMode: 'cutout' }
    const m = toGltf(s, { target: 'rtx' })
    const pbr = m.pbrMetallicRoughness as Record<string, unknown>
    expect([pbr.roughnessFactor, pbr.metallicFactor]).toEqual([0.2, 0.5])
    expect((plain.pbrMetallicRoughness as Record<string, unknown>).roughnessFactor).not.toBe(0.2)
    const ext = m.extensions as Record<string, Record<string, unknown>>
    expect(ext.KHR_materials_specular.specularFactor).toBe(0.3)
    expect([ext.KHR_materials_clearcoat.clearcoatFactor, ext.KHR_materials_clearcoat.clearcoatRoughnessFactor]).toEqual([0.8, 0.4])
    expect((m.normalTexture as { scale: number }).scale).toBe(2)
    expect([m.doubleSided, m.alphaMode]).toEqual([true, 'MASK'])
    // the recorded fields only: the translucency the skin was parsed with stays
    expect(ext.KHR_materials_scatter).toEqual((plain.extensions as Record<string, unknown>).KHR_materials_scatter)
  })
  it("volume skin walks with Iray's own albedo and reach, and leaves through the skin map", () => {
    const s = parseDsonSurface('Face', CASES.find((c) => c.name === 'Face')!.ch, tex)
    const m = forGlb(toGltf(s, { target: 'rtx', skinMode: 'volume' })) as GltfMaterial
    const ext = m.extensions as Record<string, Record<string, unknown>>
    // the map is the exit's colour (base colour), not the walk's albedo
    expect(ext.KHR_materials_scatter.multiscatterColorTexture).toBeUndefined()
    expect((m.pbrMetallicRoughness as Record<string, unknown>).baseColorTexture).toBeTruthy()
    expect(readable(ext.KHR_materials_volume)).toMatchSnapshot()
    expect(readable(ext.KHR_materials_scatter)).toMatchSnapshot()
    // the renderer's inversion of the multiscatter colour gives back the measured single-scatter albedo
    const medium = volumeMedium(s.translucency!.subsurface)
    const g = medium.anisotropy
    const back = [medium.multiscatter.r, medium.multiscatter.g, medium.multiscatter.b].map((rho) => singleScatterAlbedo(rho, g))
    back.forEach((a, i) => expect(a).toBeCloseTo(medium.albedo[i], 4))
    // no measurements: Jensen's skin1; blue is the densest channel, so its attenuation is exp(-1)
    const torso = parseDsonSurface('Torso', CASES.find((c) => c.name === 'Torso')!.ch, tex)
    const vol = (toGltf(torso, { target: 'rtx', skinMode: 'volume' }).extensions as Record<string, Record<string, number[]>>).KHR_materials_volume
    expect(vol.attenuationDistance).toBeCloseTo(1 / (1010 + 480), 7)
    expect(vol.attenuationColor[2]).toBeCloseTo(Math.exp(-1), 4)
  })

  const extOf = (name: string, skinMode?: 'thin' | 'volume') => {
    const s = parseDsonSurface(name, CASES.find((c) => c.name === name)!.ch, tex)
    return toGltf(s, { target: 'rtx', skinMode }).extensions as Record<string, Record<string, unknown>>
  }

  it('a cornea stays glass when it has translucency', () => {
    const ext = extOf('Eye Moisture', 'volume')
    expect(ext.KHR_materials_scatter).toBeUndefined()
    expect(ext.KHR_materials_ior.ior).toBe(1.336)
    expect(ext.KHR_materials_transmission.transmissionFactor).toBe(1)
    expect(ext.KHR_materials_volume).toMatchObject({ thicknessFactor: 0 })
  })

  it('nails and teeth scatter at the surface and keep their roughness', () => {
    for (const [name, roughness] of [['Fingernails', 0.15], ['Teeth', 0.2]] as const) {
      const s = parseDsonSurface(name, CASES.find((c) => c.name === name)!.ch, tex)
      const m = toGltf(s, { target: 'rtx', skinMode: 'volume' })
      const pbr = m.pbrMetallicRoughness as Record<string, number>
      const ext = m.extensions as Record<string, Record<string, unknown>>
      expect(pbr.roughnessFactor).toBe(roughness)
      expect(ext.KHR_materials_volume).toMatchObject({ thicknessFactor: 0 })
      expect(ext.KHR_materials_scatter.scatterAnisotropy).toBe(-0.8)
    }
  })

  it('bakes a normal map and a bump map into one slot', () => {
    const s = parseDsonSurface('Forearm', CASES.find((c) => c.name === 'Forearm')!.ch, tex)
    const slot = (toGltf(s, { target: 'rtx' }).normalTexture as { slot: { op: string; bumpStrength: number } }).slot
    expect(slot.op).toBe('normal-bump')
    expect(slot.bumpStrength).toBe(0.6)
  })

  it('keeps the tight lobe when it is not a separate coat', () => {
    const s = parseDsonSurface('Torso', closeLobes(), tex)
    const factor = (toGltf(s, { target: 'rtx' }).extensions as Record<string, Record<string, number>>).KHR_materials_specular.specularFactor
    // dualF = 0.4 * 0.5 * 2 = 0.4, and the lobes are too close to split, so the whole share stays
    expect(factor).toBeCloseTo(0.4, 5)
  })

  it('puts a displaced tight lobe back into the base specular under a top coat', () => {
    const s = parseDsonSurface('Arms', coatedLobes(), tex)
    const ext = toGltf(s, { target: 'rtx' }).extensions as Record<string, Record<string, number>>
    expect(ext.KHR_materials_clearcoat.clearcoatFactor).toBeCloseTo(0.2, 5)
    // base dual 0.3 plus the 0.1 that the top coat pushed out of the clearcoat slot
    expect(ext.KHR_materials_specular.specularFactor).toBeCloseTo(0.4, 5)
    s.edits = { specular: 0.15 }
    const over = toGltf(s, { target: 'rtx' }).extensions as Record<string, Record<string, number>>
    expect(over.KHR_materials_specular.specularFactor).toBe(0.15)
  })
})

/** Two dual lobes within 0.05 of each other, and no glossy layer, so the tight share is not a coat. */
function closeLobes() {
  return channels([
    ['Base Color', [1, 1, 1]],
    ['Glossy Layered Weight', 0],
    ['Dual Lobe Specular Weight', 0.4],
    ['Dual Lobe Specular Reflectivity', 0.5],
    ['Specular Lobe 1 Roughness', 0.4],
    ['Specular Lobe 2 Roughness', 0.38],
    ['Dual Lobe Specular Ratio', 0.5],
  ])
}

/** A promoted tight lobe under a top coat, which takes the only clearcoat slot. */
function coatedLobes() {
  return channels([
    ['Base Color', [1, 1, 1]],
    ['Glossy Layered Weight', 0],
    ['Dual Lobe Specular Weight', 0.4],
    ['Dual Lobe Specular Reflectivity', 0.5],
    ['Specular Lobe 1 Roughness', 0.6],
    ['Specular Lobe 2 Roughness', 0.2],
    ['Dual Lobe Specular Ratio', 0.75],
    ['Top Coat Weight', 0.2],
    ['Top Coat Roughness', 0.1],
  ])
}
