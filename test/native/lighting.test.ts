// The Light tab as the native renderer's `lighting.set` patch, and its `lighting` topic back: what
// the panel sends comes back as the same values, so a topic update leaves an unchanged panel alone.

import { describe, expect, it } from 'vitest'
import { fromTopic, lightingPatch, savedLighting, type LightingTopic } from '../../src/lib/native/lighting'
import type { LightingState } from '../../src/lib/viewer/Lighting'
import type { RasterOptions } from '../../src/lib/viewer/Viewer'

// the viewer's defaults, written out: importing them would load three and the denoiser
const defaultLighting: LightingState = {
  envSource: 'studio',
  envName: 'Studio (built-in)',
  plainColor: '#808080',
  envIntensity: 1,
  envRotation: 0,
  background: 'blurred',
  backgroundColor: '#2a2d33',
  backgroundBlur: 0.35,
  sunEnabled: true,
  sunIntensity: 2.2,
  sunAzimuth: 35,
  sunElevation: 50,
  sunColor: '#fff4e6',
  sunShadowSoftness: 3,
}
const defaultRaster: RasterOptions = {
  ao: true,
  aoRadius: 0.35,
  aoIntensity: 1,
  taa: true,
  shadows: true,
  floor: true,
  ground: 'floor',
  shadowSize: 4096,
  contactHardening: true,
  toneMap: 'aces',
  exposure: 1,
}

/** What the renderer publishes after applying `patch` to its defaults (fv_lighting.cpp's toJson). */
function topicAfter(patch: ReturnType<typeof lightingPatch>, extra: Partial<LightingTopic['env']> = {}): LightingTopic {
  const base: LightingTopic = {
    env: { source: 'studio', path: '', intensity: 1, rotation: 0, background: 'blurred', blur: 0.35, color: '#2a2d33', plainColor: '#808080', skyPreset: 0 },
    sun: { enabled: true, intensity: 2.2, azimuth: 35, elevation: 50, color: '#fff4e6', softness: 3, shadows: true },
    shadow: { size: 4096, contactHardening: true, bias: 1, normalBias: 1.5 },
    ground: { mode: 'floor', height: 'auto', color: '#5a5d62', roughness: 0.9, darkness: 0.6, fade: 3 },
    tonemap: { method: 'aces', exposure: 1, contrast: 1, saturation: 1, vignette: 0, temperature: 6500, tint: 0 },
  }
  return {
    env: { ...base.env, ...patch.env, ...extra } as LightingTopic['env'],
    sun: { ...base.sun, ...patch.sun } as LightingTopic['sun'],
    shadow: { ...base.shadow, ...patch.shadow } as LightingTopic['shadow'],
    ground: { ...base.ground, ...patch.ground } as LightingTopic['ground'],
    tonemap: { ...base.tonemap, ...patch.tonemap } as LightingTopic['tonemap'],
  }
}

describe('native lighting mapping', () => {
  const light: LightingState = {
    ...defaultLighting,
    envSource: 'hdr',
    envName: 'studio_small.hdr',
    envIntensity: 1.4,
    envRotation: -75,
    background: 'color',
    backgroundColor: '#112233',
    sunAzimuth: -120,
    sunElevation: 12,
    sunShadowSoftness: 6,
  }
  const raster: RasterOptions = { ...defaultRaster, shadows: false, ground: 'catcher', floor: true, shadowSize: 2048, contactHardening: false, toneMap: 'agx', exposure: 1.3 }

  it('sends what the panel shows, in its units', () => {
    const p = lightingPatch(light, raster, 'C:/hdri/studio_small.hdr')
    expect(p.env).toMatchObject({ source: 'hdr', path: 'C:/hdri/studio_small.hdr', intensity: 1.4, rotation: -75, background: 'color', color: '#112233' })
    expect(p.sun).toMatchObject({ azimuth: -120, elevation: 12, softness: 6, shadows: false })
    expect(p.shadow).toEqual({ size: 2048, contactHardening: false })
    expect(p.ground).toEqual({ mode: 'catcher' })
    expect(p.tonemap).toEqual({ method: 'agx', exposure: 1.3 })
    // the panel's name for the image is the renderer's to report
    expect(p.env).not.toHaveProperty('name')
  })

  it('falls back to the studio when an HDR source has no file', () => {
    const p = lightingPatch(light, raster, null)
    expect(p.env?.source).toBe('studio')
    expect(p.env).not.toHaveProperty('path')
  })

  it('round-trips through the topic', () => {
    const p = lightingPatch(light, raster, 'C:/hdri/studio_small.hdr')
    const v = fromTopic(topicAfter(p, { name: 'studio_small.hdr', size: [2048, 1024], loading: false }))!
    expect(v).not.toBeNull()
    for (const [k, value] of Object.entries(v.lighting)) expect(light[k as keyof LightingState], k).toEqual(value)
    for (const [k, value] of Object.entries(v.raster)) expect(raster[k as keyof RasterOptions], k).toEqual(value)
    expect(v.hdri).toBe('C:/hdri/studio_small.hdr')
    expect(v.loading).toBe(false)
  })

  it('reads presets and failed loads back', () => {
    // a DAZ environment preset: its HDR, the sun off, the dome drawn
    const preset = topicAfter(lightingPatch(defaultLighting, defaultRaster, null), {
      source: 'hdr',
      path: 'D:/DAZ/Runtime/Textures/Maui.hdr',
      background: 'environment',
      name: 'Maui.hdr',
      loading: true,
    })
    preset.sun.enabled = false
    const v = fromTopic(preset)!
    expect(v.lighting).toMatchObject({ envSource: 'hdr', envName: 'Maui.hdr', background: 'environment', sunEnabled: false })
    expect(v.hdri).toBe('D:/DAZ/Runtime/Textures/Maui.hdr')
    expect(v.loading).toBe(true)
    // back on the studio: no HDRI to remember; a sky leaves it alone
    expect(fromTopic(topicAfter(lightingPatch(defaultLighting, defaultRaster, null)))!.hdri).toBeNull()
    expect(fromTopic(topicAfter(lightingPatch({ ...defaultLighting, envSource: 'sky' }, defaultRaster, null)))!.hdri).toBeUndefined()
  })

  it('keeps the floor checkbox in step with the ground', () => {
    const v = fromTopic(topicAfter(lightingPatch(defaultLighting, { ...defaultRaster, ground: 'off' }, null)))!
    expect(v.raster).toMatchObject({ ground: 'off', floor: false })
  })

  it('ignores what is not a lighting topic', () => {
    expect(fromTopic(null)).toBeNull()
    expect(fromTopic({ env: {} })).toBeNull()
  })

  it('saves the state without the loaded image name', () => {
    const s = savedLighting(light, raster)
    expect(s.light).not.toHaveProperty('envName')
    expect(s.light.envRotation).toBe(-75)
    expect(s.raster).toEqual({ shadows: false, floor: true, ground: 'catcher', shadowSize: 2048, contactHardening: false, toneMap: 'agx', exposure: 1.3 })
  })
})
