import { describe, expect, it, vi } from 'vitest'

vi.mock('@tauri-apps/api/core', () => ({ Channel: class {}, invoke: vi.fn(), isTauri: () => false }))

import { withDefaults, defaultSettings, type Settings } from '../src/lib/ipc'
import { RECENT_MORPHS } from '../src/lib/morphList'
import { identityGrade } from '../src/lib/options'

describe('stored settings', () => {
  it('renders skin measured, and moves a file still on the Iray volume to it once', () => {
    expect(withDefaults({}).rtxSkinMode).toBe('measured')
    expect(withDefaults({}).rtxSolidGlass).toBe(false)
    expect(withDefaults({ settingsVersion: 5, rtxSkinMode: 'volume' }).rtxSkinMode).toBe('measured')
    expect(withDefaults({ settingsVersion: 3, rtxSkinMode: 'thin' }).rtxSkinMode).toBe('measured')
    expect(withDefaults({ settingsVersion: 5, rtxSkinMode: 'thin' }).rtxSkinMode).toBe('thin')
    // chosen again after the move, it stays
    expect(withDefaults({ settingsVersion: 6, rtxSkinMode: 'volume' }).rtxSkinMode).toBe('volume')
  })

  it('starts with no favourite or recent dials', () => {
    expect(withDefaults({}).morphFavorites).toEqual([])
    expect(withDefaults({}).morphRecent).toEqual([])
    expect(defaultSettings.morphFavorites).toEqual([])
  })

  it('keeps the dials it can read, once each, and the recent list short', () => {
    const stored = {
      morphFavorites: ['a', 3, 'b', 'a'],
      morphRecent: [...Array.from({ length: 40 }, (_, i) => `m${i}`), null],
    } as unknown as Parameters<typeof withDefaults>[0]
    const s = withDefaults(stored)
    expect(s.morphFavorites).toEqual(['a', 'b'])
    expect(s.morphRecent).toHaveLength(RECENT_MORPHS)
    expect(s.morphRecent[0]).toBe('m0')
    expect(withDefaults({ morphFavorites: 'x' } as unknown as Parameters<typeof withDefaults>[0]).morphFavorites).toEqual([])
  })

  it('has the backdrop as its own, moved out of the saved lighting of a file from before the World tab', () => {
    const none = { kind: 'none', seed: 1, size: 60, density: 1, relief: 1, air: 6, mature: false, wind: 0, windFrom: 90, radius: 20, sea: 0.55, waves: 0.5, places: 1, planet: '', bodies: [{ radius: 3.5, distance: 150, azimuth: -60, elevation: 30, color: '#9a958e', kind: 'rock' }] }
    expect(withDefaults({}).backdrop).toEqual(none)
    const old = { lighting: { light: {}, raster: { ground: 'floor', backdrop: 'forest', backdropSeed: 9, backdropMature: true, backdropWind: 20 } } } as unknown as Parameters<typeof withDefaults>[0]
    const moved = withDefaults(old)
    expect(moved.backdrop).toEqual({ ...none, kind: 'forest', seed: 9, mature: true, wind: 20 })
    expect(moved.lighting!.raster).toEqual({ ground: 'floor' })
    // its own wins, and is read within the renderer's ranges
    const both = { backdrop: { kind: 'meadow', size: 900 }, lighting: { light: {}, raster: { backdrop: 'forest' } } } as unknown as Parameters<typeof withDefaults>[0]
    expect(withDefaults(both).backdrop).toEqual({ ...none, kind: 'meadow', size: 200 })
    expect(withDefaults({ backdrop: 'meadow' } as unknown as Parameters<typeof withDefaults>[0]).backdrop).toEqual(none)
  })

  it("moves a file's old exposure field into the saved lighting, which replaced it", () => {
    const old = { exposure: 1.6 } as unknown as Parameters<typeof withDefaults>[0]
    expect(withDefaults(old).lighting).toEqual({ light: {}, raster: { exposure: 1.6 } })
    expect(withDefaults({ exposure: 1 } as unknown as Parameters<typeof withDefaults>[0]).lighting).toBeNull()
    const both = { exposure: 2, lighting: { light: {}, raster: { exposure: 0.5 } } } as unknown as Parameters<typeof withDefaults>[0]
    expect(withDefaults(both).lighting?.raster.exposure).toBe(0.5)
    expect('exposure' in withDefaults({})).toBe(false)
    expect('exposure' in withDefaults(old)).toBe(false)
  })

  it('reads the texture cache size and folder, or their defaults', () => {
    expect(withDefaults({}).textureCacheGb).toBe(20)
    expect(withDefaults({}).textureCacheDir).toBeNull()
    expect(withDefaults({ textureCacheGb: 50, textureCacheDir: 'D:/Cache' }).textureCacheGb).toBe(50)
    expect(withDefaults({ textureCacheGb: 50, textureCacheDir: 'D:/Cache' }).textureCacheDir).toBe('D:/Cache')
    const junk = { textureCacheGb: -3, textureCacheDir: '  ' } as unknown as Parameters<typeof withDefaults>[0]
    expect(withDefaults(junk).textureCacheGb).toBe(20)
    expect(withDefaults(junk).textureCacheDir).toBeNull()
  })

  it("doesn't save the switches for what is now the only way figures are made", () => {
    type Old = Parameters<typeof withDefaults>[0] & { figureGpuRefine?: boolean; figureDazSkinning?: boolean; figureDazOrder?: boolean }
    const settings = withDefaults({ figureGpuRefine: false, figureDazSkinning: true, figureDazOrder: true } as Old)
    for (const old of ['figureGpuRefine', 'figureDazSkinning', 'figureDazOrder']) expect(old in settings).toBe(false)
  })

  it("moves the old DLSS input size to the DLSS mode of the same size, and doesn't save the old field", () => {
    type Old = Parameters<typeof withDefaults>[0] & { rtxDlssInput?: number }
    const from = (rtxDlssInput: number) => withDefaults({ settingsVersion: 7, rtxDlssInput } as Old)
    expect(from(2).rtxDlssQuality).toBe(1)
    expect(from(1).rtxDlssQuality).toBe(2)
    expect(from(0).rtxDlssQuality).toBe(4)
    expect('rtxDlssInput' in from(1)).toBe(false)
    expect(withDefaults({}).rtxDlssQuality).toBe(1)
    expect(withDefaults({ settingsVersion: 8, rtxDlssQuality: 3 }).rtxDlssQuality).toBe(3)
  })

  it('drops the old choice of denoiser: ray reconstruction is the only one', () => {
    for (const rtxDenoiser of ['oidn', 'optix', 'rr']) {
      const s = withDefaults({ settingsVersion: 9, rtxDenoiser, rtxDenoise: true } as Partial<Settings>)
      expect('rtxDenoiser' in s).toBe(false)
      expect(s.rtxDenoise).toBe(true)
    }
  })

  it('drops the DLSS refine: a file on it refines by accumulation', () => {
    const s = withDefaults({ settingsVersion: 10, rtxRefine: true, rtxRefineMode: 'dlss', rtxDlssStillSamples: 8 } as Partial<Settings>)
    expect('rtxRefineMode' in s).toBe(false)
    expect('rtxDlssStillSamples' in s).toBe(false)
    expect(s.rtxRefine).toBe(true)
  })

  it('gives the still 32 bounces and the moving view 8, moving a file on the old 8 and keeping a chosen limit', () => {
    expect(defaultSettings).toMatchObject({ rtxMaxBounces: 32, rtxMovingBounces: 8 })
    const from = (rtxMaxBounces: number, rtxMovingBounces: number, settingsVersion = 9) => {
      const s = withDefaults({ settingsVersion, rtxMaxBounces, rtxMovingBounces })
      return [s.rtxMaxBounces, s.rtxMovingBounces]
    }
    expect(from(8, 0)).toEqual([32, 8]) // the old default: the moving view keeps its 8
    expect(from(8, 4)).toEqual([32, 4])
    expect(from(20, 0)).toEqual([20, 0]) // chosen: stays, the moving view with it
    expect(from(12, 6)).toEqual([12, 6])
    expect(from(8, 0, 10)).toEqual([8, 0]) // chosen after the change
  })

  it('keeps detail pixel by pixel: the old share of the raw image is dropped and the default taken', () => {
    type Old = Parameters<typeof withDefaults>[0] & { rtxDenoiseBlend?: unknown }
    const s = withDefaults({ settingsVersion: 10, rtxDenoiseBlend: 0 } as Old)
    expect('rtxDenoiseBlend' in s).toBe(false)
    expect(s.rtxKeepDetail).toBe(0.4)
    expect(withDefaults({ rtxKeepDetail: 0.7 }).rtxKeepDetail).toBe(0.7)
  })

  it("doesn't save the hidden light reuse choice", () => {
    type Old = Parameters<typeof withDefaults>[0] & { rtxLightReuse?: unknown }
    for (const v of ['always', 'moving', 'off']) expect('rtxLightReuse' in withDefaults({ rtxLightReuse: v } as Old)).toBe(false)
  })

  it("keeps play mode's eye on, or off once put off", () => {
    expect(defaultSettings.playEye).toBe(true)
    expect(withDefaults({}).playEye).toBe(true)
    expect(withDefaults({ playEye: false }).playEye).toBe(false)
    expect(withDefaults({ playEye: 'no' } as unknown as Parameters<typeof withDefaults>[0]).playEye).toBe(true)
  })

  it("remembers the folder a garment's map was picked from, or none", () => {
    expect(defaultSettings.lastTextureDir).toBeNull()
    expect(withDefaults({}).lastTextureDir).toBeNull()
    expect(withDefaults({ lastTextureDir: 'D:/Textures' }).lastTextureDir).toBe('D:/Textures')
    expect(withDefaults({ lastTextureDir: ' ' }).lastTextureDir).toBeNull()
    expect(withDefaults({ lastTextureDir: 4 } as unknown as Parameters<typeof withDefaults>[0]).lastTextureDir).toBeNull()
  })

  it('keeps the saved lighting presets it can read, a value added since taking its default', () => {
    expect(withDefaults({}).lightPresets).toEqual([])
    const stored = {
      lightPresets: [
        { id: 'saved:a', name: 'Dusk', hdri: null, lighting: { envSource: 'sky', sunAzimuth: 120, envName: 'x', exposureFollowsSun: false } },
        { id: 'saved:b', name: ' ', lighting: {} },
        { id: 3, name: 'Bad', lighting: {} },
        null,
      ],
    } as unknown as Parameters<typeof withDefaults>[0]
    const [dusk, ...rest] = withDefaults(stored).lightPresets
    expect(rest).toEqual([])
    expect(dusk).toMatchObject({ id: 'saved:a', name: 'Dusk', hdri: null })
    expect(dusk.lighting).toMatchObject({ envSource: 'sky', sunAzimuth: 120, sunSeason: 'summer', sunIntensity: 2.2 })
    expect(dusk.lighting).not.toHaveProperty('envName')
    expect(dusk.lighting).not.toHaveProperty('exposureFollowsSun')
  })

  it('keeps the saved looks it can read, clamped, and a look on in the saved lighting', () => {
    const stored = {
      looks: [{ id: 'mine-1', name: 'Mine', contrast: 9 }, { id: 'mine-2', name: ' ' }, { name: 'No id' }, null],
      lighting: { light: {}, raster: { look: { id: 'mine-1', name: 'Mine', grain: -1 }, lookStrength: 0.5 } },
    } as unknown as Parameters<typeof withDefaults>[0]
    const s = withDefaults(stored)
    expect(s.looks).toHaveLength(1)
    expect(s.looks[0]).toMatchObject({ id: 'mine-1', name: 'Mine', contrast: 2, gain: [1, 1, 1] })
    // a look on from before looks were the sliders': folded into them
    expect(s.lighting!.raster).not.toHaveProperty('look')
    expect(s.lighting!.raster).not.toHaveProperty('lookStrength')
    expect(s.lighting!.raster.grade).toEqual(identityGrade)
    const warm = withDefaults({ lighting: { light: {}, raster: { saturation: 0.8, look: { id: 'w', name: 'W', saturation: 1.5, warmth: 20 }, lookStrength: 0.5 } } } as unknown as Parameters<typeof withDefaults>[0]).lighting!.raster
    expect(warm.saturation).toBeCloseTo(0.8 * 1.25, 12)
    expect(warm.grade?.warmth).toBe(10)
    expect(warm.contrast).toBe(1)
    const bad = withDefaults({ lighting: { light: {}, raster: { look: 'noir' } } } as unknown as Parameters<typeof withDefaults>[0]).lighting!.raster
    expect(bad).not.toHaveProperty('look')
    expect(bad).not.toHaveProperty('grade')
    expect(withDefaults({ lighting: { light: {}, raster: { grade: { grain: 5 } } } } as unknown as Parameters<typeof withDefaults>[0]).lighting!.raster.grade?.grain).toBe(1)
    expect(defaultSettings.looks).toEqual([])
  })

  it("reads the harmony's pinned colour and scheme, or none and complementary", () => {
    expect(withDefaults({ harmonyAnchor: '#B0562B', harmonyScheme: 'triadic' } as unknown as Parameters<typeof withDefaults>[0])).toMatchObject({ harmonyAnchor: '#b0562b', harmonyScheme: 'triadic' })
    expect(withDefaults({ harmonyAnchor: 'copper', harmonyScheme: 'rainbow' } as unknown as Parameters<typeof withDefaults>[0])).toMatchObject({ harmonyAnchor: null, harmonyScheme: 'complementary' })
    expect(defaultSettings).toMatchObject({ harmonyAnchor: null, harmonyScheme: 'complementary' })
  })
})
