// The glTF material each kind of DAZ surface exports as, for our renderer and for other tools,
// and what a live edit of it sends. Texture slots are shown by what they ask for.

import { describe, expect, it } from 'vitest'
import { parseDsonSurface } from '../../src/lib/materials/parse/dson'
import { forGlb, forLive, toGltf, type GltfMaterial, type TextureSlot } from '../../src/lib/rtx/gltf'
import { stubTextures } from '../materials/describe'
import { CASES } from '../materials/surfaces'

/** Slots as readable text, textures by name. */
function readable(value: unknown): unknown {
  if (Array.isArray(value)) return value.map(readable)
  if (!value || typeof value !== 'object') return value
  const o = value as Record<string, unknown>
  if ('slot' in o) {
    const slot = o.slot as TextureSlot
    const name = (t: { name: string } | null) => t?.name ?? '-'
    const desc =
      slot.op === 'metal-rough'
        ? `metal-rough(${name(slot.roughness)}, ${name(slot.metalness)})`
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
  it('volume skin mode', () => {
    const s = parseDsonSurface('Face', CASES.find((c) => c.name === 'Face')!.ch, tex)
    const m = forGlb(toGltf(s, { target: 'rtx', skinMode: 'volume' })) as GltfMaterial
    expect(readable((m.extensions as Record<string, unknown>).KHR_materials_volume)).toMatchSnapshot()
  })
})
