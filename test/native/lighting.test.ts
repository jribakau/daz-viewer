// The Light tab as the native renderer's `lighting.set` patch, and its `lighting` topic back: what
// the panel sends comes back as the same values, so a topic update leaves an unchanged panel alone.

import { describe, expect, it } from 'vitest'
import { RAIN_SHUTTER, TINT_MAX, WHITE_BALANCE_MAX, WHITE_BALANCE_MIN, autoWhiteBalance, HAZE_EVEN_TRACK, HAZE_FARTHEST, HAZE_HIGHEST, HAZE_LOWEST, HAZE_NEAREST, SOFTNESS_MAX, heightText, heightTrack, trackHeight, cameraReading, cloudLightOf, followsClouds, fromTopic, hdrSunAngles, lightingPatch, savedLighting, sizeTrack, sunWidth, trackSoftness, visibilityText, widthSoftness, type LightingTopic } from '../../src/lib/native/lighting'
import { defaultLighting, defaultRaster, identityGrade, lookOf, type LightingState, type RasterOptions } from '../../src/lib/options'
import { skyShare, sunExposure } from '../../src/lib/sunPath'
import { cameraExposure, shutterFor } from '../../src/lib/camera'
import { IMAGE_LOOKS, lookValues } from '../../src/lib/imageLooks'

/** What the renderer publishes after applying `patch` to its defaults (fv_lighting.cpp's toJson). */
function topicAfter(patch: ReturnType<typeof lightingPatch>, extra: Partial<LightingTopic['env']> = {}): LightingTopic {
  const base: LightingTopic = {
    env: { source: 'studio', path: '', intensity: 1, rotation: 0, background: 'blurred', blur: 0.35, color: '#2a2d33', plainColor: '#808080', skyPreset: 0 },
    sun: { enabled: true, intensity: 2.2, azimuth: 35, elevation: 50, color: '#fff4e6', softness: 3 },
    clouds: { coverage: 0, thickness: 1.45, seed: 0, type: 'cumulus', mid: 0, high: 0, drift: 0, driftFrom: 90 },
    haze: { enabled: false, visibility: 100, glow: 0.7, height: 0, patches: 0 },
    ground: { mode: 'floor', height: 'auto', color: '#7c7c7c', roughness: 0.9, darkness: 0.6, fade: 3, water: 0, ripples: 0.25, depth: 0.5, waves: 0.4 },
    tonemap: { method: 'aces', exposure: 1, contrast: 1, saturation: 1, vignette: 0, temperature: 6500, tint: 0, bloom: 0, star: 0, localShadows: 0, localHighlights: 0, toe: 0.5, shoulder: 0.5, highlightsToWhite: 0.5 },
  }
  return {
    env: { ...base.env, ...patch.env, ...extra } as LightingTopic['env'],
    sun: { ...base.sun, ...patch.sun } as LightingTopic['sun'],
    moon: { enabled: false, azimuth: 0, elevation: -90, phase: 0.5, light: false, ...patch.moon } as LightingTopic['moon'],
    night: { enabled: false, siderealTime: 0, latitude: 45, turn: 0, ...patch.night } as LightingTopic['night'],
    clouds: { ...base.clouds!, ...patch.clouds } as LightingTopic['clouds'],
    haze: { ...base.haze!, ...patch.haze } as LightingTopic['haze'],
    rain: { rate: 0, wind: 0, windFrom: 90, shutter: 1 / 60, falling: true, ...patch.rain } as LightingTopic['rain'],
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
  const raster: RasterOptions = {
    ...defaultRaster,
    ground: 'catcher',
    toneMap: 'agx',
    exposure: 1.3,
    whiteBalance: 4200,
    tint: -0.012,
    contrast: 1.15,
    saturation: 0.8,
    vignette: 0.2,
  }

  it('sends what the panel shows, in its units', () => {
    const p = lightingPatch(light, raster, 'C:/hdri/studio_small.hdr')
    expect(p.env).toMatchObject({ source: 'hdr', path: 'C:/hdri/studio_small.hdr', intensity: 1.4, rotation: -75, background: 'color', color: '#112233' })
    expect(p.sun).toMatchObject({ azimuth: -120, elevation: 12, softness: 6 })
    // the raster view's shadow map went with it (protocol 17)
    expect(p.sun).not.toHaveProperty('shadows')
    expect(p).not.toHaveProperty('shadow')
    expect(p.ground).toEqual({ mode: 'catcher', water: 0, ripples: 0.25, depth: 0.5, waves: 0.4 })
    expect(p.tonemap).toEqual({
      method: 'agx',
      exposure: 1.3,
      temperature: 4200,
      tint: -0.012,
      contrast: 1.15,
      saturation: 0.8,
      vignette: 0.2,
      // an HDR has no clouds to follow (protocol 35)
      followClouds: false,
      skyShare: skyShare(light),
      // no grade, so no look (protocol 39)
      look: null,
      lookStrength: 1,
      // no bloom (protocol 40)
      bloom: 0,
      star: 0,
      // no local exposure (protocol 41)
      localShadows: 0,
      localHighlights: 0,
      // the Shaped curve's handles at their middles (protocol 43)
      toe: 0.5,
      shoulder: 0.5,
      // Khronos's own rate to white (protocol 63)
      highlightsToWhite: 0.5,
      // the exposure not adapting to the view (protocol 84)
      adapt: false,
    })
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

  it('sends the rain only while it rains, with the wind the clouds blow from and the camera shutter', () => {
    const off = lightingPatch({ ...defaultLighting, rainRate: 10 }, defaultRaster, null)
    expect(off.rain?.rate).toBe(0)
    const wet: LightingState = { ...defaultLighting, rainEnabled: true, rainRate: 10, rainWind: 4, cloudDriftFrom: 200 }
    const simple = lightingPatch(wet, { ...defaultRaster, exposureMode: 'simple' }, null)
    expect(simple.rain).toEqual({ rate: 10, wind: 4, windFrom: 200, shutter: RAIN_SHUTTER, falling: true })
    const manual = lightingPatch(wet, { ...defaultRaster, exposureMode: 'manual', shutter: 1 / 500 }, null)
    expect(manual.rain?.shutter).toBe(1 / 500)
    // back from the topic: on with its rate; off keeps the app's rate
    const back = fromTopic(topicAfter(simple))!
    expect(back.lighting.rainEnabled).toBe(true)
    expect(back.lighting.rainRate).toBe(10)
    expect(fromTopic(topicAfter(off))!.lighting).not.toHaveProperty('rainRate')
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

  it('reads the ground back', () => {
    const v = fromTopic(topicAfter(lightingPatch(defaultLighting, { ...defaultRaster, ground: 'off' }, null)))!
    expect(v.raster).toMatchObject({ ground: 'off' })
  })

  it('sends the water on the floor and reads it back', () => {
    const p = lightingPatch(defaultLighting, { ...defaultRaster, groundWater: 0.6, groundRipples: 0.1 }, null)
    expect(p.ground).toEqual({ mode: 'floor', water: 0.6, ripples: 0.1, depth: 0.5, waves: 0.4 })
    expect(fromTopic(topicAfter(p))!.raster).toMatchObject({ groundWater: 0.6, groundRipples: 0.1 })
    // a renderer from before protocol 22 has none: the panel keeps its own
    const old = topicAfter(p) as { ground: Partial<LightingTopic['ground']> }
    delete old.ground.water
    delete old.ground.ripples
    expect(fromTopic(old)!.raster.groundWater).toBeUndefined()
  })

  it('sends a body of water and reads it back', () => {
    const p = lightingPatch(defaultLighting, { ...defaultRaster, ground: 'water', groundDepth: 1.2, groundWaves: 0.8 }, null)
    expect(p.ground).toMatchObject({ mode: 'water', depth: 1.2, waves: 0.8 })
    expect(fromTopic(topicAfter(p))!.raster).toMatchObject({ ground: 'water', groundDepth: 1.2, groundWaves: 0.8 })
  })

  it('has nothing of the backdrop, which is a state of its own', () => {
    expect(lightingPatch(defaultLighting, defaultRaster, null)).not.toHaveProperty('backdrop')
    expect(savedLighting(defaultLighting, defaultRaster).raster).not.toHaveProperty('backdrop')
    // nor does a topic that still has one (a renderer from before protocol 70) put it among the raster options
    const old = { ...topicAfter({}), backdrop: { kind: 'meadow', seed: 5 } }
    expect(fromTopic(old)!.raster).not.toHaveProperty('backdrop')
  })

  it("sends the sky's clouds and reads them back", () => {
    const p = lightingPatch({ ...defaultLighting, envSource: 'sky', cloudCoverage: 0.4, cloudThickness: 2.5, cloudSeed: 3, cloudType: 'stratus' }, defaultRaster, null)
    expect(p.clouds).toEqual({ coverage: 0.4, thickness: 2.5, seed: 3, type: 'stratus', mid: 0, high: 0, drift: 0, driftFrom: 90 })
    expect(fromTopic(topicAfter(p))!.lighting).toMatchObject({ cloudCoverage: 0.4, cloudThickness: 2.5, cloudSeed: 3, cloudType: 'stratus' })
    // a renderer of protocol 31 had clouds but no kinds of them: its clouds are cumulus
    const untyped = topicAfter(p)
    delete untyped.clouds!.type
    expect(fromTopic(untyped)!.lighting.cloudType).toBe('cumulus')
    // the tiers over the low one: altocumulus and cirrus, each its own cover
    const tiers = lightingPatch({ ...defaultLighting, envSource: 'sky', cloudMidCoverage: 0.3, cloudHighCoverage: 0.6 }, defaultRaster, null)
    expect(tiers.clouds).toMatchObject({ coverage: 0, mid: 0.3, high: 0.6 })
    expect(fromTopic(topicAfter(tiers))!.lighting).toMatchObject({ cloudCoverage: 0, cloudMidCoverage: 0.3, cloudHighCoverage: 0.6 })
    // a renderer from before the tiers (protocol 33) has none over the low one
    const lowOnly = topicAfter(p)
    delete lowOnly.clouds!.mid
    delete lowOnly.clouds!.high
    expect(fromTopic(lowOnly)!.lighting).toMatchObject({ cloudMidCoverage: 0, cloudHighCoverage: 0 })
    // the wind (protocol 68): sent and read back; a renderer from before it has the clouds still
    const windy = lightingPatch({ ...defaultLighting, envSource: 'sky', cloudCoverage: 0.3, cloudDrift: 40, cloudDriftFrom: -30 }, defaultRaster, null)
    expect(windy.clouds).toMatchObject({ drift: 40, driftFrom: -30 })
    expect(fromTopic(topicAfter(windy))!.lighting).toMatchObject({ cloudDrift: 40, cloudDriftFrom: -30 })
    const still = topicAfter(windy)
    delete still.clouds!.drift
    delete still.clouds!.driftFrom
    expect(fromTopic(still)!.lighting).toMatchObject({ cloudDrift: 0, cloudDriftFrom: 90 })
    // a renderer from before protocol 31 has none: the panel keeps its own
    const old = topicAfter(p) as Partial<LightingTopic>
    delete old.clouds
    expect(fromTopic(old)!.lighting.cloudCoverage).toBeUndefined()
  })

  it("sends how far one sees through the sky's air and reads it back; the atmosphere's own until set", () => {
    expect(lightingPatch({ ...defaultLighting, envSource: 'sky' }, defaultRaster, null).env!.skyVisibility).toBe(0)
    const hazy = lightingPatch({ ...defaultLighting, envSource: 'sky', skyVisibility: 12 }, defaultRaster, null)
    expect(hazy.env!.skyVisibility).toBe(12)
    expect(fromTopic(topicAfter(hazy, { skyVisibility: 12 }))!.lighting.skyVisibility).toBe(12)
    // a renderer that says nothing of it leaves the panel's
    const older = topicAfter(hazy)
    delete older.env.skyVisibility
    expect(fromTopic(older)!.lighting.skyVisibility).toBeUndefined()
  })

  it('sends the haze and reads it back, off until switched on', () => {
    expect(lightingPatch(defaultLighting, defaultRaster, null).haze).toEqual({ enabled: false, visibility: 100, glow: 0.7, height: 0, patches: 0 })
    const p = lightingPatch({ ...defaultLighting, hazeEnabled: true, hazeVisibility: 25, hazeGlow: 0.5, hazeHeight: 1.5, hazePatches: 0.4 }, defaultRaster, null)
    expect(p.haze).toEqual({ enabled: true, visibility: 25, glow: 0.5, height: 1.5, patches: 0.4 })
    expect(fromTopic(topicAfter(p))!.lighting).toMatchObject({ hazeEnabled: true, hazeVisibility: 25, hazeGlow: 0.5, hazeHeight: 1.5, hazePatches: 0.4 })
    // a renderer from before protocol 38 has no height or patches: even
    const even = topicAfter(p)
    delete even.haze!.height
    delete even.haze!.patches
    expect(fromTopic(even)!.lighting).toMatchObject({ hazeHeight: 0, hazePatches: 0 })
    // a renderer from before protocol 36 has none: the panel keeps its own
    const old = topicAfter(p) as Partial<LightingTopic>
    delete old.haze
    expect(fromTopic(old)!.lighting.hazeEnabled).toBeUndefined()
  })

  it("leaves the haze out of a preset's look: the scene's air stays when one is put on", () => {
    const look = lookOf({ ...defaultLighting, hazeEnabled: true, hazeVisibility: 25 })
    expect(look).not.toHaveProperty('hazeEnabled')
    expect(look).not.toHaveProperty('hazeVisibility')
    expect(look).not.toHaveProperty('hazeGlow')
    expect(look).not.toHaveProperty('hazeHeight')
    expect(look).not.toHaveProperty('hazePatches')
    expect(look.sunAzimuth).toBe(defaultLighting.sunAzimuth)
  })

  it('shows and sets the visibility to two figures, on a track from a smoky room to a city', () => {
    expect([7.25, 45.4, 123, 1499].map(visibilityText)).toEqual(['7.3', '45', '120', '1500'])
    expect(HAZE_NEAREST).toBeLessThan(defaultLighting.hazeVisibility)
    expect(HAZE_FARTHEST).toBeGreaterThan(defaultLighting.hazeVisibility)
  })

  it("sets the haze's height on a log track whose far end is even", () => {
    expect(trackHeight(heightTrack(1.5))).toBe(1.5)
    expect(trackHeight(heightTrack(HAZE_LOWEST))).toBe(HAZE_LOWEST)
    expect(trackHeight(heightTrack(HAZE_HIGHEST))).toBe(HAZE_HIGHEST)
    expect(heightTrack(0)).toBe(HAZE_EVEN_TRACK)
    expect(trackHeight(HAZE_EVEN_TRACK)).toBe(0)
    expect([heightText(0), heightText(0.73), heightText(12)]).toEqual(['Even', '0.73 m', '12 m'])
  })

  it("sends the grade as the renderer's look at full strength, and reads it back, keeping the panel's own while it grades alike", () => {
    const noir = IMAGE_LOOKS.find((p) => p.look.id === 'noir')!.look
    const R = { ...raster, ...lookValues(noir) }
    const p = lightingPatch(light, R, 'C:/hdri/studio_small.hdr')
    expect(p.tonemap?.look).toMatchObject({ ...R.grade, contrast: 1, saturation: 1, vignette: 0, tint: 0 })
    expect(p.tonemap?.lookStrength).toBe(1)
    expect(p.tonemap?.contrast).toBe(noir.contrast)
    // the renderer's copy, a new object grading alike: the panel's stays
    const topic = topicAfter(p)
    topic.tonemap.look = structuredClone(p.tonemap!.look!)
    const same = fromTopic(topic, { lighting: light, raster: R })!
    expect(same.raster.grade).toBe(R.grade)
    expect(same.raster.contrast).toBe(noir.contrast)
    // one the renderer changed (clamped, or an undo's) comes in
    topic.tonemap.look = { ...structuredClone(p.tonemap!.look!), grain: 0.9 }
    expect(fromTopic(topic, { lighting: light, raster: R })!.raster.grade?.grain).toBe(0.9)
  })

  it('sends no look for no grade, and reads none as none', () => {
    const p = lightingPatch(light, raster, null)
    expect(p.tonemap?.look).toBeNull()
    const noir = IMAGE_LOOKS.find((p) => p.look.id === 'noir')!.look
    // the merge patch that took it off dropped the key; the strength stays
    const off = topicAfter(p)
    delete off.tonemap.look
    expect(fromTopic(off, { lighting: light, raster: { ...raster, ...lookValues(noir) } })!.raster.grade).toEqual(identityGrade)
  })

  it("folds a look at a strength (an undo past this change) into the sliders, and leaves an older renderer's grade the panel's", () => {
    const noir = IMAGE_LOOKS.find((p) => p.look.id === 'noir')!.look
    const topic = topicAfter(lightingPatch(light, raster, null))
    topic.tonemap.look = structuredClone(noir)
    topic.tonemap.lookStrength = 0.5
    const v = fromTopic(topic, { lighting: light, raster })!
    expect(v.raster.contrast).toBeCloseTo(raster.contrast * (1 + (noir.contrast - 1) * 0.5), 12)
    expect(v.raster.grade?.mono).toBe(0.5)
    // before protocol 39 there are no looks at all: the panel's grade is left as it is
    const older = topicAfter(lightingPatch(light, raster, null))
    delete older.tonemap.look
    delete older.tonemap.lookStrength
    expect(fromTopic(older, { lighting: light, raster })!.raster).not.toHaveProperty('grade')
  })

  it('ignores what is not a lighting topic', () => {
    expect(fromTopic(null)).toBeNull()
    expect(fromTopic({ env: {} })).toBeNull()
  })

  it('saves the state without the loaded image name', () => {
    const s = savedLighting(light, raster)
    expect(s.light).not.toHaveProperty('envName')
    expect(s.light.envRotation).toBe(-75)
    expect(s.raster).toEqual({
      ground: 'catcher',
      groundWater: 0,
      groundRipples: 0.25,
      groundDepth: 0.5,
      groundWaves: 0.4,
      toneMap: 'agx',
      exposure: 1.3,
      exposureMode: 'simple',
      shutter: 1 / 250,
      iso: 100,
      whiteBalance: 4200,
      tint: -0.012,
      contrast: 1.15,
      saturation: 0.8,
      vignette: 0.2,
      grade: identityGrade,
      bloom: 0,
      star: 0,
      localShadows: 0,
      localHighlights: 0,
      adaptExposure: false,
      toe: 0.5,
      shoulder: 0.5,
      highlightsToWhite: 0.5,
    })
  })

  it('sends bloom and its star, and reads them back; an older renderer leaves the panel its own', () => {
    const p = lightingPatch(defaultLighting, { ...defaultRaster, bloom: 0.04, star: 0.3 }, null)
    expect(p.tonemap).toMatchObject({ bloom: 0.04, star: 0.3 })
    expect(fromTopic(topicAfter(p))!.raster).toMatchObject({ bloom: 0.04, star: 0.3 })
    const older = topicAfter(p)
    delete older.tonemap.bloom
    delete older.tonemap.star
    expect(fromTopic(older)!.raster).not.toHaveProperty('bloom')
  })

  it('sends local exposure, and reads it back; an older renderer leaves the panel its own', () => {
    const p = lightingPatch(defaultLighting, { ...defaultRaster, localShadows: 0.6, localHighlights: 0.4 }, null)
    expect(p.tonemap).toMatchObject({ localShadows: 0.6, localHighlights: 0.4 })
    expect(fromTopic(topicAfter(p))!.raster).toMatchObject({ localShadows: 0.6, localHighlights: 0.4 })
    const older = topicAfter(p)
    delete older.tonemap.localShadows
    delete older.tonemap.localHighlights
    expect(fromTopic(older)!.raster).not.toHaveProperty('localShadows')
  })

  it('sends the Shaped curve and its handles, and reads them back; an older renderer leaves the panel its own', () => {
    const p = lightingPatch(defaultLighting, { ...defaultRaster, toneMap: 'shaped', toe: 0.2, shoulder: 0.9 }, null)
    expect(p.tonemap).toMatchObject({ method: 'shaped', toe: 0.2, shoulder: 0.9 })
    expect(fromTopic(topicAfter(p))!.raster).toMatchObject({ toneMap: 'shaped', toe: 0.2, shoulder: 0.9 })
    const older = topicAfter(p)
    delete older.tonemap.toe
    delete older.tonemap.shoulder
    expect(fromTopic(older)!.raster).not.toHaveProperty('toe')
  })

  it('sends the exposure adapting to the view, and reads it back; not for a manual camera, nor from an older renderer', () => {
    const on = { ...defaultRaster, adaptExposure: true }
    const p = lightingPatch(defaultLighting, on, null)
    expect(p.tonemap).toMatchObject({ adapt: true })
    expect(lightingPatch(defaultLighting, defaultRaster, null).tonemap).toMatchObject({ adapt: false })
    expect(fromTopic(topicAfter(p))!.raster).toMatchObject({ adaptExposure: true })
    // in auto it adapts too; a manual camera is as it is set, and keeps the switch for when it is not
    expect(lightingPatch(defaultLighting, { ...on, exposureMode: 'auto' }, null).tonemap).toMatchObject({ adapt: true })
    const manual = { ...on, exposureMode: 'manual' as const }
    const sent = lightingPatch(defaultLighting, manual, null)
    expect(sent.tonemap).toMatchObject({ adapt: false })
    expect(fromTopic(topicAfter(sent), { lighting: defaultLighting, raster: manual })!.raster).not.toHaveProperty('adaptExposure')
    // saved with the rest
    expect(savedLighting(defaultLighting, on).raster).toMatchObject({ adaptExposure: true })
    const older = topicAfter(p)
    delete older.tonemap.adapt
    expect(fromTopic(older)!.raster).not.toHaveProperty('adaptExposure')
  })

  it('sends highlights to white, and reads it back; an older renderer leaves the panel its own', () => {
    const p = lightingPatch(defaultLighting, { ...defaultRaster, highlightsToWhite: 0.85 }, null)
    expect(p.tonemap).toMatchObject({ highlightsToWhite: 0.85 })
    expect(fromTopic(topicAfter(p))!.raster).toMatchObject({ highlightsToWhite: 0.85 })
    const older = topicAfter(p)
    delete older.tonemap.highlightsToWhite
    expect(fromTopic(older)!.raster).not.toHaveProperty('highlightsToWhite')
  })
})

describe("White balance › Auto", () => {
  it("takes the renderer's reading within the sliders' ranges", () => {
    expect(autoWhiteBalance({ found: true, temperature: 3100, tint: -0.004, clamped: false })).toEqual({ patch: { whiteBalance: 3100, tint: -0.004 }, clamped: false })
    // past the slider's top, though in the renderer's range: its edge, and said so
    expect(autoWhiteBalance({ found: true, temperature: 14000, tint: 0.035 })).toEqual({ patch: { whiteBalance: WHITE_BALANCE_MAX, tint: TINT_MAX }, clamped: true })
    // the renderer's own edge
    expect(autoWhiteBalance({ found: true, temperature: WHITE_BALANCE_MIN, tint: 0, clamped: true })?.clamped).toBe(true)
  })

  it('has nothing to set for a frame with no light to read', () => {
    expect(autoWhiteBalance({ found: false })).toBeNull()
    expect(autoWhiteBalance({ found: true, temperature: NaN, tint: 0 })).toBeNull()
  })
})

describe("the physical sky's exposure", () => {
  const dusk: LightingState = { ...defaultLighting, envSource: 'sky', sunElevation: -2 }
  const raster: RasterOptions = { ...defaultRaster, exposure: 0.65 }
  const k = sunExposure(dusk)

  it("sends the panel's exposure times the sky's for the sun's height", () => {
    expect(k).toBeGreaterThan(10)
    expect(lightingPatch(dusk, raster, null).tonemap?.exposure).toBeCloseTo(0.65 * k, 9)
    expect(lightingPatch({ ...dusk, exposureFollowsSun: false }, raster, null).tonemap?.exposure).toBe(0.65)
    expect(lightingPatch({ ...dusk, envSource: 'studio' }, raster, null).tonemap?.exposure).toBe(0.65)
    // within the renderer's range
    expect(lightingPatch({ ...dusk, sunElevation: -10 }, { ...raster, exposure: 1e4 }, null).tonemap?.exposure).toBe(1e8)
  })

  it('reads it back as the panel had it', () => {
    const now = { lighting: dusk, raster }
    const v = fromTopic(topicAfter(lightingPatch(dusk, raster, null)), now)!
    expect(v.raster.exposure).toBe(0.65)
    // without the panels to hand: the sky's part taken off
    expect(fromTopic(topicAfter(lightingPatch(dusk, raster, null)))!.raster.exposure).toBeCloseTo(0.65, 9)
  })

  it('gives back the slider an undo across the sun takes the renderer to', () => {
    // the renderer back at sunset with exposure 1.2 then; the panels still at dusk with 0.65
    const sunset: LightingState = { ...dusk, sunElevation: 0 }
    const before = topicAfter(lightingPatch(sunset, { ...raster, exposure: 1.2 }, null))
    const v = fromTopic(before, { lighting: dusk, raster })!
    expect(v.lighting.sunElevation).toBe(0)
    expect(v.raster.exposure).toBeCloseTo(1.2, 9)
  })
})

describe('a physical camera', () => {
  const dusk: LightingState = { ...defaultLighting, envSource: 'sky', sunElevation: -2 }
  const simple: RasterOptions = { ...defaultRaster, exposure: 0.65 }

  it('in auto, picks the shutter that gives what the meter asks for, the same picture as simple', () => {
    const auto: RasterOptions = { ...simple, exposureMode: 'auto', iso: 400 }
    const r = cameraReading(dusk, auto, 2.8)
    expect(r.metered).toBeCloseTo(0.65 * sunExposure(dusk), 9)
    expect(r.shutter).toBeCloseTo(shutterFor(r.metered, 2.8, 400), 12)
    expect(lightingPatch(dusk, auto, null, 2.8).tonemap?.exposure).toBeCloseTo(lightingPatch(dusk, simple, null).tonemap!.exposure!, 9)
    // a meter always reads: with Follows the sun off as well
    expect(cameraReading({ ...dusk, exposureFollowsSun: false }, auto, 2.8).metered).toBeCloseTo(r.metered, 9)
  })

  it('in auto, runs out of shutter in bright light wide open, and is over', () => {
    const noon: LightingState = { ...defaultLighting, envSource: 'sky', sunElevation: 68 }
    const r = cameraReading(noon, { ...simple, exposure: 1, exposureMode: 'auto', iso: 25600 }, 1.2)
    expect(r.shutter).toBe(1 / 8000)
    expect(r.exposure).toBeGreaterThan(r.metered * 4)
  })

  it('in manual, takes the light as it is: the sun going down darkens it', () => {
    const manual: RasterOptions = { ...simple, exposureMode: 'manual', shutter: 1 / 2000, iso: 100 }
    const noon: LightingState = { ...defaultLighting, envSource: 'sky', sunElevation: 68 }
    expect(lightingPatch(noon, manual, null, 2.8).tonemap?.exposure).toBeCloseTo(cameraExposure(2.8, 1 / 2000, 100), 9)
    expect(lightingPatch(dusk, manual, null, 2.8).tonemap?.exposure).toBeCloseTo(cameraExposure(2.8, 1 / 2000, 100), 9)
    // and the aperture is the lens's: two stops wider, four times the light
    expect(lightingPatch(noon, manual, null, 1.4).tonemap!.exposure! / lightingPatch(noon, manual, null, 2.8).tonemap!.exposure!).toBeCloseTo(4, 9)
  })

  it('reads its own exposure back as it was, and an undo of it as the shutter', () => {
    const manual: RasterOptions = { ...simple, exposureMode: 'manual', shutter: 1 / 500, iso: 200 }
    const now = { lighting: dusk, raster: manual, lens: { fStop: 4 } }
    const mine = fromTopic(topicAfter(lightingPatch(dusk, manual, null, 4)), now)!
    expect(mine.raster.exposure).toBe(0.65)
    expect(mine.raster).not.toHaveProperty('shutter')
    // the renderer back on 1/125 s: the panel's shutter follows, the rest as it is
    const before = fromTopic(topicAfter(lightingPatch(dusk, { ...manual, shutter: 1 / 125 }, null, 4)), now)!
    expect(before.raster.shutter).toBeCloseTo(1 / 125, 12)
    expect(before.raster.exposure).toBe(0.65)
  })
})

describe("the sun's size", () => {
  it('is the light seen 0.15° wide a unit, up to a 30° softbox', () => {
    expect(sunWidth(SOFTNESS_MAX)).toBeCloseTo(30, 9)
    expect(widthSoftness(sunWidth(7.3))).toBeCloseTo(7.3, 9)
    // the default is a studio key, a softbox 20° across
    expect(sunWidth(defaultLighting.sunShadowSoftness)).toBeCloseTo(20, 9)
  })

  it('runs its slider on the square root, the real sun a seventh of the way along', () => {
    expect(sizeTrack(0)).toBe(0)
    expect(sizeTrack(SOFTNESS_MAX)).toBe(1)
    expect(sizeTrack(1e4)).toBe(1)
    expect(trackSoftness(sizeTrack(42))).toBeCloseTo(42, 9)
    expect(sizeTrack(widthSoftness(0.53))).toBeGreaterThan(0.12)
  })
})

describe('hdrSunAngles', () => {
  it("aims the sun at the HDR's own, within the sliders' ranges", () => {
    expect(hdrSunAngles({ env: { sun: { azimuth: 120.5, elevation: 30 } } })).toEqual({ sunAzimuth: 120.5, sunElevation: 30 })
    // a sun below the horizon goes to the slider's lowest
    expect(hdrSunAngles({ env: { sun: { azimuth: -30, elevation: -25 } } })).toEqual({ sunAzimuth: -30, sunElevation: -10 })
    expect(hdrSunAngles({ env: { sun: null } })).toBeNull()
    expect(hdrSunAngles(null)).toBeNull()
  })
})

describe('the exposure under clouds', () => {
  const noon: LightingState = { ...defaultLighting, envSource: 'sky', sunElevation: 60, cloudCoverage: 0.8 }
  const simple: RasterOptions = { ...defaultRaster, exposure: 1.3 }

  it('follows them where the camera meters the sky: simple following it, or auto; not manual', () => {
    expect(followsClouds(noon, simple)).toBe(true)
    expect(followsClouds({ ...noon, exposureFollowsSun: false }, simple)).toBe(false)
    expect(followsClouds({ ...noon, exposureFollowsSun: false }, { ...simple, exposureMode: 'auto' })).toBe(true)
    expect(followsClouds(noon, { ...simple, exposureMode: 'manual' })).toBe(false)
    expect(followsClouds({ ...noon, envSource: 'hdr' }, simple)).toBe(false)
  })

  it("sends the share of the light the sky gives, and its own exposure: the renderer gives back what the clouds take", () => {
    const p = lightingPatch(noon, simple, null)
    expect(p.tonemap).toMatchObject({ followClouds: true, skyShare: skyShare(noon) })
    expect(p.tonemap!.exposure).toBe(lightingPatch({ ...noon, cloudCoverage: 0 }, simple, null).tonemap!.exposure)
  })

  it("reads the renderer's measure of them, 1 from one before it", () => {
    const t = topicAfter(lightingPatch(noon, simple, null))
    expect(cloudLightOf(t)).toBe(1)
    expect(cloudLightOf({ ...t, tonemap: { ...t.tonemap, cloudLight: 0.25 } })).toBe(0.25)
    expect(cloudLightOf(null)).toBe(1)
  })

  it('leaves the panel as it is when a new bake measures them again', () => {
    const t = topicAfter(lightingPatch(noon, simple, null))
    const v = fromTopic({ ...t, tonemap: { ...t.tonemap, cloudLight: 0.25 } }, { lighting: noon, raster: simple })!
    expect(v.raster.exposure).toBe(1.3)
  })

  it("shows the meter reading them: a manual camera's needle moves, auto's shutter opens", () => {
    const manual: RasterOptions = { ...simple, exposure: 1, exposureMode: 'manual', shutter: 1 / 500, iso: 100 }
    const clear = cameraReading(noon, manual, 4)
    const under = cameraReading(noon, manual, 4, 0.25)
    expect(under.metered).toBeCloseTo(clear.metered * 4, 9)
    expect(under.exposure).toBe(clear.exposure)
    const auto: RasterOptions = { ...manual, exposureMode: 'auto' }
    expect(cameraReading(noon, auto, 4, 0.25).shutter! / cameraReading(noon, auto, 4).shutter!).toBeCloseTo(4, 9)
    // the simple camera not following the sky reads nothing of them
    expect(cameraReading({ ...noon, exposureFollowsSun: false }, simple, 4, 0.25).metered).toBe(1.3)
  })
})
