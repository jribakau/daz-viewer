import { describe, expect, it } from 'vitest'
import { MIX_GROUPS, completeMix, lampGroupOptions, mixNeutral, neutralMix, shownGroups, stopsText, withLevel } from '../src/lib/lightMix'
import { defaultLighting, defaultRaster, lookOf } from '../src/lib/options'
import { fromTopic, lightingPatch, type LightingTopic } from '../src/lib/native/lighting'

describe('the light mix', () => {
  it('starts with every group as it is lit', () => {
    expect(mixNeutral(neutralMix())).toBe(true)
    expect(mixNeutral(defaultLighting.mix)).toBe(true)
    expect(defaultLighting.mixKeep).toBe(false)
  })

  it('changes one group and leaves the others', () => {
    const mix = withLevel(neutralMix(), 'sun', { stops: 1.5 })
    expect(mix.sun).toEqual({ on: true, stops: 1.5, tint: '#ffffff' })
    expect(mix.sky).toEqual(neutralMix().sky)
    expect(mixNeutral(mix)).toBe(false)
    expect(mixNeutral(withLevel(neutralMix(), 'glow', { on: false }))).toBe(false)
    expect(mixNeutral(withLevel(neutralMix(), 'lamps', { tint: '#FFFFFF' }))).toBe(true)
  })

  it('lists a lamp group once a light is in it, or its level was changed', () => {
    expect(shownGroups(neutralMix(), [])).toEqual(['sky', 'sun', 'glow', 'lamps'])
    expect(shownGroups(neutralMix(), [0, 2])).toEqual(['sky', 'sun', 'glow', 'lamps', 'lamps3'])
    expect(shownGroups(withLevel(neutralMix(), 'lamps2', { stops: -1 }), [])).toEqual(['sky', 'sun', 'glow', 'lamps', 'lamps2'])
    expect(lampGroupOptions.map((o) => o.label)).toEqual(['Lamps', 'Lamps 2', 'Lamps 3'])
  })

  it('reads a mix from a file or a topic: every group, each value in range', () => {
    const read = completeMix({ sun: { stops: 20 }, glow: { on: false, tint: 'red' }, lamps: { tint: '#ff8800' } })
    expect(read.sun.stops).toBe(8)
    expect(read.glow).toEqual({ on: false, stops: 0, tint: '#ffffff' })
    expect(read.lamps.tint).toBe('#ff8800')
    expect(Object.keys(read)).toEqual([...MIX_GROUPS])
    expect(completeMix(undefined)).toEqual(neutralMix())
  })

  it('writes stops with their sign', () => {
    expect(stopsText(0)).toBe('0')
    expect(stopsText(1.5)).toBe('+1.5')
    expect(stopsText(-2)).toBe('-2')
    expect(stopsText(0.04)).toBe('0')
  })

  it('is sent with the lighting and read back', () => {
    expect(lightingPatch(defaultLighting, defaultRaster, null).mix).toEqual({ keep: false, ...neutralMix() })
    const mix = withLevel(withLevel(neutralMix(), 'sun', { stops: -1 }), 'lamps2', { on: false, tint: '#ffd0a0' })
    const p = lightingPatch({ ...defaultLighting, mix, mixKeep: true }, defaultRaster, null)
    expect(p.mix).toEqual({ keep: true, ...mix })
    // the renderer's topic gives it back
    const topic = { ...baseTopic(), mix: p.mix } as LightingTopic
    expect(fromTopic(topic)!.lighting).toMatchObject({ mixKeep: true, mix })
    // a renderer from before protocol 79 has none: the panel keeps its own
    expect(fromTopic(baseTopic())!.lighting.mix).toBeUndefined()
  })

  it('is the scene\'s, not a preset\'s', () => {
    const look = lookOf({ ...defaultLighting, mix: withLevel(neutralMix(), 'sky', { stops: 2 }), mixKeep: true }) as Record<string, unknown>
    expect('mix' in look).toBe(false)
    expect('mixKeep' in look).toBe(false)
  })
})

function baseTopic(): LightingTopic {
  return {
    env: { source: 'studio', path: '', intensity: 1, rotation: 0, background: 'blurred', blur: 0.35, color: '#2a2d33', plainColor: '#808080', skyPreset: 0 },
    sun: { enabled: true, intensity: 2.2, azimuth: 35, elevation: 50, color: '#fff4e6', softness: 3 },
    ground: { mode: 'floor', height: 'auto', color: '#7c7c7c', roughness: 0.9, darkness: 0.6, fade: 3, water: 0, ripples: 0.25, depth: 0.5, waves: 0.4 },
    tonemap: { method: 'aces', exposure: 1, contrast: 1, saturation: 1, vignette: 0, temperature: 6500, tint: 0, bloom: 0, star: 0, localShadows: 0, localHighlights: 0, toe: 0.5, shoulder: 0.5, highlightsToWhite: 0.5 },
  } as unknown as LightingTopic
}
